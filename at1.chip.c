// Wokwi Custom Chip - For docs and examples see:
// https://docs.wokwi.com/chips-api/getting-started
//
// SPDX-License-Identifier: MIT
// Copyright 2023 Borsoizin

#include "wokwi-api.h"
#include <stdio.h>
#include <stdlib.h>

static pin_t input;
static pin_t output;

static void update_output(void *user_data) {
  (void)user_data;
  pin_dac_write(output, 0.60f * pin_adc_read(input));
}

void chip_init(void) {
  input = pin_init("IN", ANALOG);
  output = pin_init("OUT", ANALOG);

  timer_config_t config = {
    .callback = update_output,
    .user_data = NULL,
  };

  timer_t timer = timer_init(&config);
  timer_start(timer, 10000, true);
}