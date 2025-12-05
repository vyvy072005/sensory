#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include <stdio.h>
#include "esp_log.h"

#define PIN_STEP 3
#define PIN_DIR 2
#define PIN_ENC_SW 10
#define PIN_ENC_DT 11
#define PIN_ENC_CLK 25

static const char* TAG = "ENCODER_MODE";

typedef enum {
    MODE_ROTATE_CW,
    MODE_ROTATE_CCW,
    MODE_IDLE,
    MODE_BETWEEN_POSITIONS
} mode_t;

volatile mode_t current_mode = MODE_IDLE;
volatile int current_mode_index = 0; // индекс для циклического переключения режимов

volatile int encoder_position = 0;
volatile bool encoder_button_pressed = false;

volatile int step_delay_us = 1000;  // стартовая задержка 1мс
#define MIN_DELAY_US 100
#define MAX_DELAY_US 3000
#define SPEED_ADJUST_STEP 200

// Параметры для режима "между"
int steps_to_move_fixed = 90; // количество шагов для режима между
volatile int steps_done = 0;
bool moving_forward = true; // направление движения

// Для отслеживания состояния
static volatile bool last_clk_state = 0;

// ISR вращения энкодера (на изменение CLK)
void IRAM_ATTR enc_rotary_isr(void* arg) {
    bool clk_state = gpio_get_level(PIN_ENC_CLK);
    bool dt_state = gpio_get_level(PIN_ENC_DT);
    // Обработка только при смене CLK
    if (clk_state != last_clk_state) {
        if (dt_state != clk_state) {
            encoder_position++;
        } else {
            encoder_position--;
        }
        last_clk_state = clk_state;
        // Можно добавить лог для отладки
        // ESP_EARLY_LOGI(TAG, "ISR: clk: %d, dt: %d, encoder_position: %d", clk_state, dt_state, encoder_position);
    }
}

// ISR для кнопки
void IRAM_ATTR enc_button_isr(void* arg) {
    encoder_button_pressed = true;
}

// Инициализация GPIO
void gpio_init() {
    gpio_config_t io_conf = {0};

    // STEP и DIR
    io_conf.intr_type = GPIO_INTR_DISABLE;
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pin_bit_mask = (1ULL << PIN_STEP) | (1ULL << PIN_DIR);
    gpio_config(&io_conf);

    // энкодер: CLK и DT
    io_conf.intr_type = GPIO_INTR_ANYEDGE;
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pin_bit_mask = (1ULL << PIN_ENC_CLK) | (1ULL << PIN_ENC_DT);
    gpio_config(&io_conf);

    // Кнопка
    io_conf.intr_type = GPIO_INTR_NEGEDGE;
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pin_bit_mask = (1ULL << PIN_ENC_SW);
    gpio_config(&io_conf);

    gpio_install_isr_service(0);
    gpio_isr_handler_add(PIN_ENC_CLK, enc_rotary_isr, NULL);
    gpio_isr_handler_add(PIN_ENC_SW, enc_button_isr, NULL);
}

// Выполнить один шаг
void perform_step() {
    gpio_set_level(PIN_STEP, 1);
    esp_rom_delay_us(10);
    gpio_set_level(PIN_STEP, 0);
    esp_rom_delay_us(step_delay_us);
}

void movement_task(void* arg) {
    while (1) {
        if (current_mode == MODE_ROTATE_CW || current_mode == MODE_ROTATE_CCW) {
            gpio_set_level(PIN_DIR, current_mode == MODE_ROTATE_CW ? 1 : 0);
            perform_step();
        } 
        else if (current_mode == MODE_BETWEEN_POSITIONS) {
            if (steps_done < steps_to_move_fixed) {
                gpio_set_level(PIN_DIR, moving_forward ? 1 : 0);
                perform_step();
                steps_done++;
            } else {
                moving_forward = !moving_forward;
                steps_done = 0;
            }
        } 
        else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

// Объявление массива режимов
mode_t modes[] = {MODE_ROTATE_CW, MODE_ROTATE_CCW, MODE_BETWEEN_POSITIONS};

void control_task(void* arg) {
    int last_encoder_position = encoder_position;  // инициализация
    while (1) {
        if (encoder_button_pressed) {
            encoder_button_pressed = false;
            // Переключение режима по нажатию
            current_mode_index = (current_mode_index + 1) % (sizeof(modes) / sizeof(modes[0]));
            current_mode = modes[current_mode_index];

            if (current_mode == MODE_BETWEEN_POSITIONS) {
                steps_done = 0; // сброс счетчика
                moving_forward = true; // старт вперед
                ESP_LOGI(TAG, "Режим: движение туда и обратно");
            } else if (current_mode == MODE_ROTATE_CW) {
                ESP_LOGI(TAG, "Режим: вращение по ЧАСОВОЙ");
            } else if (current_mode == MODE_ROTATE_CCW) {
                ESP_LOGI(TAG, "Режим: вращение ПРОТИВ ЧАСОВОЙ");
            }
        }

        // Обновление скорости по вращению энкодера
        int delta = encoder_position - last_encoder_position;
        if (delta != 0) {
            int change = delta * SPEED_ADJUST_STEP;
            step_delay_us -= change;
            if (step_delay_us < MIN_DELAY_US) step_delay_us = MIN_DELAY_US;
            if (step_delay_us > MAX_DELAY_US) step_delay_us = MAX_DELAY_US;
            ESP_LOGI(TAG, "delta: %d, изменение: %d, задержка: %d мкс", delta, change, step_delay_us);
            last_encoder_position = encoder_position;
        }

        // Обработка режима между позициями
        if (current_mode == MODE_BETWEEN_POSITIONS) {
            if (steps_done < steps_to_move_fixed) {
                gpio_set_level(PIN_DIR, moving_forward ? 1 : 0);
                perform_step();
                steps_done++;
            } else {
                moving_forward = !moving_forward;
                steps_done = 0;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main() {
    esp_log_level_set(TAG, ESP_LOG_INFO);
    gpio_init();
    // Создаем задачи
    xTaskCreate(movement_task, "movement_task", 2048, NULL, 5, NULL);
    xTaskCreate(control_task, "control_task", 2048, NULL, 5, NULL);
}