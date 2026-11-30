# projeto_oic
Repositório do projeto da matéria Objetos Inteligentes Conectados

O protótipo usa um ESP32 para ler um sensor de gases MQ-2 e acionar um LED e um buzzer quando a leitura filtrada supera o limiar de teste. Os alertas locais continuam funcionando durante uma falha de rede. Um computador pode acompanhar o estado e as leituras pela internet, como assinante MQTT. O projeto foi avaliado em simulação e tem finalidade educacional.

## Simulação no Wokwi

Abra o [projeto no Wokwi](https://wokwi.com/projects/482058519812873217) e inicie a simulação. Os arquivos na raiz do repositório permitem recriar o projeto no editor web do Wokwi.

- `firmware.ino` contém o firmware para o ESP32-DevKitC V4, compatível com Arduino-ESP32 3.x. Para recriar o projeto no Wokwi, copie o conteúdo para a aba `sketch.ino` do editor web.
- `diagram.json` contém a placa, os componentes e as ligações.
- `at1.chip.c` e `at1.chip.json` definem o atenuador virtual ligado entre a saída analógica do MQ-2 e o GPIO34. Seu código usa apenas os pinos `IN` e `OUT`.
- `libraries.txt` fixa a dependência PubSubClient na versão 2.8.

Com a simulação rodando, ajuste o valor de concentração do MQ-2 e acompanhe `media=` no monitor serial. Mantenha a média em 2.000 contagens ou mais por 1 segundo para disparar o alarme. Reduza-a para 1.800 ou menos por 3 segundos para desligá-lo.

## Hardware e ligações

| Componente | Função e interface |
| --- | --- |
| ESP32-DevKitC V4 com ESP32-WROOM-32E | Processamento, ADC de 12 bits e Wi-Fi integrado de 2,4 GHz |
| MQ-2 virtual | VCC em 5 V e GND comum. AOUT passa pelo AT1 e chega ao GPIO34 (ADC1). DOUT sem ligação |
| AT1 virtual | Ganho de 0,60 entre IN e OUT. Representa o divisor físico de 12 kΩ e 18 kΩ |
| LED vermelho de 5 mm | GPIO26, resistor de 330 Ω em série e retorno ao GND |
| Buzzer piezoelétrico passivo | GPIO25, resistor de 1 kΩ em série e retorno ao GND. PWM de 4 kHz |
| Analisador lógico virtual | D0 no GPIO27 (marcador de comando), D1 no GPIO26 e D2 no GPIO25 |

A montagem avaliada é virtual. A especificação física do artigo prevê protoboard de 400 pontos, jumpers e alimentação USB de 5 V. Impressão 3D, caixa e dimensões de peças de gabinete não se aplicam à montagem avaliada.

## Organização do código

| Rotina | Responsabilidade |
| --- | --- |
| `setup()` | Configura ADC, GPIOs, PWM, filas e tarefa de rede, e gera o identificador do ensaio |
| `loop()` e `sampleSensor()` | Amostram o ADC a cada 100 ms, calculam a média móvel de dez leituras e aplicam histerese e persistência |
| `updateOutputs()` | Aciona o LED e o buzzer, alternando 250 ms de som e 250 ms de silêncio durante o alarme. GPIO27 marca o comando |
| `networkTask()` e `publishReading()` | Executam a conexão Wi-Fi, o envio do estado em JSON e a reconexão em tarefa separada do alarme local |

## Acompanhamento pelo MQTT

O módulo Wi-Fi integrado liga o ESP32 à rede virtual `Wokwi-GUEST`. A biblioteca `WiFi` fornece a conexão TCP/IP e a PubSubClient publica por MQTT 3.1.1 em `test.mosquitto.org:1883`, com QoS 0. Essa porta do broker público é usada sem autenticação ou criptografia para dados sintéticos. Os comandos de teste `m` e `w` entram pela interface serial local.

Os tópicos são publicados sob `artigo/ods3/ID_DO_ENSAIO/gas01/`:

| Tópico | Conteúdo |
| --- | --- |
| `telemetria` | Amostras periódicas a cada 2 s e após mudança de estado |
| `alarme` | Mudanças de estado e republicação do estado atual após reconexão |
| `status` | Estado online retido e Last Will com `online=false` após desconexão inesperada |

Os pacotes de telemetria e alarme incluem `id`, `seq`, `evento`, `ms` desde a inicialização, `adc`, `media` e `alarme`. O assinante recebe e exibe os dados. LED e buzzer são comandados pelo firmware do ESP32.

No monitor serial a 115200 baud, copie o valor exibido em `ensaio=` e substitua `ID_DO_ENSAIO` pelo valor obtido.

```sh
mosquitto_sub -h test.mosquitto.org -p 1883 -v -t "artigo/ods3/ID_DO_ENSAIO/gas01/#"
```

No PowerShell, se o comando não for encontrado, use o caminho completo do executável. Ajuste-o se o Mosquitto estiver em outra pasta.

```powershell
& "C:\Program Files\mosquitto\mosquitto_sub.exe" -h test.mosquitto.org -p 1883 -v -t "artigo/ods3/ID_DO_ENSAIO/gas01/#"
```

No monitor serial, envie `m` para interromper o MQTT por 30 segundos ou `w` para desconectar o Wi-Fi por 30 segundos. Aumente a entrada do sensor durante a falha e observe o LED e o buzzer. Após a reconexão, o ESP32 encaminha o estado atual. O campo `seq` é compartilhado entre os tópicos de alarme e telemetria. A indicação `escrita=1` no monitor serial registra a escrita local do pacote MQTT. Confira a recepção no assinante.

O ADC é registrado em contagens de 0 a 4095. Os limiares servem aos ensaios virtuais do artigo.

## Medições de tempo

No Wokwi, atualize a aba `sketch.ino` com o conteúdo de `firmware.ino` e atualize a aba `diagram.json` com o diagrama do repositório. O analisador lógico registra o marcador de comando no GPIO27, o LED no GPIO26 e o PWM do buzzer no GPIO25.

1. Inicie a simulação, espere `mqtt=1` e abra o assinante MQTT. Comece com o alarme desligado e a média abaixo de 1.800.
2. Grave a tela com o monitor serial e o terminal do assinante lado a lado. Faça quatro disparos iguais com o MQTT conectado. Em cada disparo, leve a média a 2.000 ou mais até aparecer `ativo=1`. Entre os disparos, mantenha a média abaixo de 1.800 até aparecer `ativo=0`.
3. Pare a simulação e guarde o arquivo `wokwi-logic.vcd`. Para cada subida de `Comando`, compare seu instante de tempo com a primeira subida de `LED` e com o primeiro pulso de `Buzzer`. As diferenças são os tempos de acionamento elétrico.
4. Na gravação, localize a linha `alarme evento=... ativo=1` e a primeira mensagem no tópico `alarme` com o mesmo `evento` e `"alarme":true`. Divida a diferença dos quadros pela taxa de gravação e multiplique por 1.000 para obter milissegundos. Essa medida inclui a exibição das duas interfaces. Conserve a gravação original e a taxa de quadros.
