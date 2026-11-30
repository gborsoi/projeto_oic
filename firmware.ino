#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <esp_random.h>
#include <freertos/queue.h>
#include <freertos/task.h>

constexpr int SensorPin = 34, LedPin = 26, BuzzerPin = 25;
constexpr int CommandMarkerPin = 27;
constexpr uint32_t SampleMs = 100, TelemetryMs = 2000, RetryMs = 5000;
constexpr uint32_t FaultMs = 30000;
constexpr unsigned Window = 10;
constexpr char Broker[] = "test.mosquitto.org";
constexpr uint16_t BrokerPort = 1883;

struct Reading {
  uint32_t time;
  uint32_t transitions;
  uint16_t raw;
  float average;
  bool alarm;
  bool ready;
};

bool publishReading(PubSubClient &mqtt, const char *topic, const Reading &current,
                    uint32_t &sequence);

QueueHandle_t readings;
QueueHandle_t connectionStatus;
QueueHandle_t faultCommands;
Reading reading{};
uint16_t samples[Window]{};
unsigned sampleCount = 0, nextSample = 0;
uint32_t sum = 0, lastSample = 0, conditionSince = 0, alarmSince = 0;
uint32_t lastSerialReading = 0;
bool conditionActive = false, mqttOnline = false, buzzerReady = false;
bool toneOn = false, markedAlarm = false;
char runId[32], telemetryTopic[96], alarmTopic[96], statusTopic[96];

void sampleSensor(uint32_t now) {
  reading.raw = analogRead(SensorPin);
  reading.time = now;
  sum -= samples[nextSample];
  samples[nextSample] = reading.raw;
  sum += reading.raw;
  nextSample = (nextSample + 1) % Window;
  if (sampleCount < Window) ++sampleCount;
  reading.average = static_cast<float>(sum) / sampleCount;
  reading.ready = sampleCount == Window;

  const bool thresholdMet = reading.alarm ? reading.average <= 1800
                                           : reading.average >= 2000;
  if (!reading.ready || !thresholdMet) {
    conditionActive = false;
    return;
  }
  if (!conditionActive) {
    conditionActive = true;
    conditionSince = now;
  }
  if (now - conditionSince >= (reading.alarm ? 3000U : 1000U)) {
    reading.alarm = !reading.alarm;
    ++reading.transitions;
    conditionActive = false;
    alarmSince = now;
    Serial.printf("alarme evento=%lu ms=%lu adc=%u media=%.1f ativo=%u\n",
                  static_cast<unsigned long>(reading.transitions),
                  static_cast<unsigned long>(now), unsigned(reading.raw),
                  reading.average, unsigned(reading.alarm));
  }
}

void updateOutputs(uint32_t now) {
  const bool blink = (!reading.ready || !mqttOnline) && now % 2000 < 200;
  if (markedAlarm != reading.alarm) {
    markedAlarm = reading.alarm;
    digitalWrite(CommandMarkerPin, markedAlarm);
  }
  digitalWrite(LedPin, reading.alarm || blink);
  const bool pulse = reading.alarm && (now - alarmSince) % 500 < 250;
  if (buzzerReady && pulse != toneOn) {
    ledcWrite(BuzzerPin, pulse ? 128 : 0);
    toneOn = pulse;
  }
}

bool publishReading(PubSubClient &mqtt, const char *topic, const Reading &current,
                    uint32_t &sequence) {
  char payload[192];
  ++sequence;
  snprintf(payload, sizeof(payload),
           "{\"id\":\"%s\",\"seq\":%lu,\"evento\":%lu,\"ms\":%lu,\"adc\":%u,"
           "\"media\":%.2f,\"alarme\":%s}",
           runId, static_cast<unsigned long>(sequence),
           static_cast<unsigned long>(current.transitions),
           static_cast<unsigned long>(current.time), unsigned(current.raw),
           current.average, current.alarm ? "true" : "false");
  const bool written = mqtt.publish(topic, payload);
  Serial.printf("mqtt ms=%lu seq=%lu topico=%s escrita=%u adc=%u media=%.1f\n",
                static_cast<unsigned long>(millis()),
                static_cast<unsigned long>(sequence), topic, unsigned(written),
                unsigned(current.raw), current.average);
  return written;
}

// A rede tem uma tarefa própria para que DNS, TCP ou MQTT não atrasem o alarme.
void networkTask(void *) {
  WiFiClient transport;
  PubSubClient mqtt(transport);
  transport.setConnectionTimeout(3000);
  mqtt.setServer(Broker, BrokerPort);
  mqtt.setSocketTimeout(3);
  mqtt.setKeepAlive(10);
  char online[80], offline[80];
  snprintf(online, sizeof(online), "{\"id\":\"%s\",\"online\":true}", runId);
  snprintf(offline, sizeof(offline), "{\"id\":\"%s\",\"online\":false}", runId);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  uint32_t lastWifi = millis() - RetryMs, lastMqtt = millis() - RetryMs;
  uint32_t lastTelemetry = 0, lastTransition = 0, sequence = 0, faultSince = 0;
  bool resync = true, connected = false;
  char fault = 0;

  for (;;) {
    const uint32_t now = millis();
    char command;
    if (xQueueReceive(faultCommands, &command, 0) == pdTRUE) {
      fault = command;
      faultSince = now;
      if (fault == 'w') WiFi.disconnect();
      transport.stop();  // Encerra sem MQTT DISCONNECT para exercitar o Last Will.
      Serial.printf("falha %c ms=%lu\n", fault, static_cast<unsigned long>(now));
    }
    if (fault && now - faultSince >= FaultMs) {
      fault = 0;
      lastWifi = lastMqtt = now - RetryMs;
      Serial.printf("fim da falha ms=%lu\n", static_cast<unsigned long>(now));
    }

    connected = false;
    if (fault != 'w') {
      if (WiFi.status() != WL_CONNECTED) {
        if (now - lastWifi >= RetryMs) {
          lastWifi = now;
          Serial.printf("wifi tentando Wokwi-GUEST status=%d\n", int(WiFi.status()));
          WiFi.begin("Wokwi-GUEST", "", 6);
        }
      } else if (fault != 'm') {
        if (!mqtt.connected() && now - lastMqtt >= RetryMs) {
          lastMqtt = now;
          Serial.printf("wifi conectado ip=%s; tentando mqtt %s:%u\n",
                        WiFi.localIP().toString().c_str(), Broker, unsigned(BrokerPort));
          if (mqtt.connect(runId, statusTopic, 0, true, offline)) {
            resync = true;
            if (mqtt.publish(statusTopic, online, true)) {
              Serial.printf("mqtt conectado ms=%lu\n", static_cast<unsigned long>(millis()));
            } else {
              Serial.println("mqtt falha ao publicar status");
              transport.stop();
            }
          } else {
            Serial.printf("mqtt falhou codigo=%d\n", mqtt.state());
          }
        }
        connected = mqtt.connected() && mqtt.loop();
      }
    }
    xQueueOverwrite(connectionStatus, &connected);

    Reading current{};
    if (connected && xQueuePeek(readings, &current, 0) == pdTRUE && current.ready) {
      const bool changed = resync || current.transitions != lastTransition;
      const bool periodic = now - lastTelemetry >= TelemetryMs;
      if (changed || periodic) {
        const bool alarmSent = !changed || publishReading(mqtt, alarmTopic, current, sequence);
        const bool telemetrySent = publishReading(mqtt, telemetryTopic, current, sequence);
        if (alarmSent && telemetrySent) {
          if (resync || periodic) lastTelemetry = now;
          resync = false;
          lastTransition = current.transitions;
        } else {
          transport.stop();
          connected = false;
          xQueueOverwrite(connectionStatus, &connected);
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(LedPin, OUTPUT);
  pinMode(BuzzerPin, OUTPUT);
  pinMode(CommandMarkerPin, OUTPUT);
  digitalWrite(LedPin, LOW);
  digitalWrite(BuzzerPin, LOW);
  digitalWrite(CommandMarkerPin, LOW);
  analogReadResolution(12);
  analogSetPinAttenuation(SensorPin, ADC_11db);
  buzzerReady = ledcAttach(BuzzerPin, 4000, 8);
  if (!buzzerReady) Serial.println("Falha ao configurar PWM do buzzer");

  snprintf(runId, sizeof(runId), "oic-%08lx-%08lx",
           static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()));
  snprintf(telemetryTopic, sizeof(telemetryTopic), "artigo/ods3/%s/gas01/telemetria", runId);
  snprintf(alarmTopic, sizeof(alarmTopic), "artigo/ods3/%s/gas01/alarme", runId);
  snprintf(statusTopic, sizeof(statusTopic), "artigo/ods3/%s/gas01/status", runId);
  Serial.printf("ensaio=%s | m: falha MQTT | w: falha Wi-Fi\n", runId);

  readings = xQueueCreate(1, sizeof(Reading));
  connectionStatus = xQueueCreate(1, sizeof(bool));
  faultCommands = xQueueCreate(1, sizeof(char));
  if (!readings || !connectionStatus || !faultCommands ||
      xTaskCreate(networkTask, "mqtt", 6144, nullptr, 1, nullptr) != pdPASS) {
    Serial.println("Falha ao iniciar rede. Monitoramento local ativo.");
  }
  lastSample = millis() - SampleMs;
}

void loop() {
  const uint32_t now = millis();
  if (now - lastSample >= SampleMs) {
    lastSample = now;
    sampleSensor(now);
    if (readings) xQueueOverwrite(readings, &reading);
  }
  if (connectionStatus) xQueuePeek(connectionStatus, &mqttOnline, 0);
  updateOutputs(now);
  if (reading.ready && now - lastSerialReading >= TelemetryMs) {
    lastSerialReading = now;
    Serial.printf("leitura ms=%lu adc=%u media=%.1f alarme=%u mqtt=%u\n",
                  static_cast<unsigned long>(reading.time), unsigned(reading.raw),
                  reading.average, unsigned(reading.alarm), unsigned(mqttOnline));
  }
  if (Serial.available()) {
    const char command = Serial.read();
    if (faultCommands && (command == 'm' || command == 'w')) {
      xQueueOverwrite(faultCommands, &command);
    }
  }
  vTaskDelay(1);
}
