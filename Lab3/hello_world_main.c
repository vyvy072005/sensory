#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c.h"
#include "esp_log.h"
#include "driver/rmt_tx.h"
#include "esp_timer.h"

#define I2C_MASTER_SDA_IO 9
#define I2C_MASTER_SCL_IO 8
#define I2C_MASTER_FREQ_HZ 400000
#define I2C_MASTER_NUM I2C_NUM_0  

#define LED_GPIO 3
#define LED_MATRIX_SIZE 16

typedef struct {
    int16_t gyro_x;
    int16_t gyro_y;
    int16_t gyro_z;
} gyro_type_t;

static gyro_type_t gyro_data;

// Параметры платформ
float platform_top_x = 7.5f;  // центр верхней платформы
float platform_bottom_x = 7.5f; // центр нижней платформы

static uint8_t led_matrix[LED_MATRIX_SIZE * LED_MATRIX_SIZE * 3];

static rmt_channel_handle_t led_chan = NULL;
static rmt_encoder_handle_t led_encoder = NULL;

// Инициализация I2C
static void i2c_init() {
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ,
    };
    i2c_param_config(I2C_MASTER_NUM, &conf);
    i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);
}

// MPU6050
static esp_err_t mpu6050_write_reg(uint8_t addr, uint8_t data) {
    uint8_t buf[2] = {addr, data};
    return i2c_master_write_to_device(I2C_MASTER_NUM, 0x68, buf, sizeof(buf), pdMS_TO_TICKS(1000));
}

static esp_err_t mpu6050_read_reg(uint8_t addr, uint8_t *data, uint8_t len) {
    return i2c_master_write_read_device(I2C_MASTER_NUM, 0x68, &addr, 1, data, len, pdMS_TO_TICKS(1000));
}

static void mpu6050_init() {
    mpu6050_write_reg(0x6B, 0x00);
}

static esp_err_t mpu6050_read_gyro(gyro_type_t *data) {
    uint8_t buf[6];
    if (mpu6050_read_reg(0x43, buf, sizeof(buf)) != ESP_OK) return ESP_FAIL;
    data->gyro_x = (buf[0] << 8) | buf[1];
    data->gyro_y = (buf[2] << 8) | buf[3];
    data->gyro_z = (buf[4] << 8) | buf[5];
    return ESP_OK;
}

// Инициализация WS2812
static void ws2812_init() {
    rmt_tx_channel_config_t tx_chan_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .gpio_num = LED_GPIO,
        .mem_block_symbols = 64,
        .resolution_hz = 10000000,
        .trans_queue_depth = 4,
        .flags.with_dma = false,
    };
    rmt_new_tx_channel(&tx_chan_config, &led_chan);

    rmt_bytes_encoder_config_t bytes_encoder_config = {
        .bit0 = { .level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9 },
        .bit1 = { .level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3 },
    };
    rmt_new_bytes_encoder(&bytes_encoder_config, &led_encoder);
    rmt_enable(led_chan);
}

// Функция для получения индекса LED по координатам (x, y) с учетом порядка
int get_led_index(int x, int y) {
    // Учитываем, что строки чередуются по направлению
    // 0-я строка: слева направо
    // 1-я строка: справа налево
    

    if (x < 0 || x >= LED_MATRIX_SIZE || y < 0 || y >= LED_MATRIX_SIZE) {
        return -1; // вне границ
    }

    if (y % 2 == 0) {
        // Четная строка: слева направо
        return y * LED_MATRIX_SIZE + x;
    } else {
        // Нечетная строка: справа налево
        return y * LED_MATRIX_SIZE + (LED_MATRIX_SIZE - 1 - x);
    }
}


void draw_platforms() {
    int top_x = (int)platform_top_x;
    int bottom_x = (int)platform_bottom_x;

    // Верхняя платформа (ряд 0)
    for (int i = -2; i <= 2; i++) {
        int px = top_x + i;
        if (px >= 0 && px < LED_MATRIX_SIZE) {
            int index = get_led_index(px, 0);
            if (index >= 0) {
                led_matrix[index * 3 + 0] = 0;
                led_matrix[index * 3 + 1] = 255;
                led_matrix[index * 3 + 2] = 0;
            }
        }
    }

    // Нижняя платформа (ряд 15)
    for (int i = -2; i <= 2; i++) {
        int px = bottom_x + i;
        if (px >= 0 && px < LED_MATRIX_SIZE) {
            int index = get_led_index(px, LED_MATRIX_SIZE - 1);
            if (index >= 0) {
                led_matrix[index * 3 + 0] = 0;
                led_matrix[index * 3 + 1] = 255;
                led_matrix[index * 3 + 2] = 0;
            }
        }
    }
}

// Шарик
int ball_x = 8;
int ball_y = 8;
int ball_dir_x = 1;
int ball_dir_y = -1;

void draw_ball() {
    memset(led_matrix, 0, sizeof(led_matrix));
    int index = get_led_index(ball_x, ball_y);
    if (index >= 0) {
        led_matrix[index * 3 + 0] = 255;
        led_matrix[index * 3 + 1] = 0;
        led_matrix[index * 3 + 2] = 0;
    }
}

// Обновление позиции шарика
void update_ball() {
    int next_x = ball_x + ball_dir_x;
    int next_y = ball_y + ball_dir_y;

    // Стены по бокам
    if (next_x < 0 || next_x >= LED_MATRIX_SIZE) {
        ball_dir_x = -ball_dir_x;
        next_x = ball_x + ball_dir_x;
    }
    // Верхняя стена
    if (next_y < 0) {
        ball_dir_y = -ball_dir_y;
        next_y = ball_y + ball_dir_y;
    }

    // Нижняя граница (столкновение с платформой)
    if (next_y >= LED_MATRIX_SIZE) {
        int platform_x = (int)platform_bottom_x;
        if (next_x >= platform_x - 2 && next_x <= platform_x + 2) {
            // Отскок
            ball_dir_y = -ball_dir_y;
            next_y = ball_y + ball_dir_y;
        } else {
            // Мяч упал, сброс
            ball_x = 8;
            ball_y = 8;
            ball_dir_x = 1;
            ball_dir_y = -1;
            return;
        }
    }
    // Обновляем
    ball_x = next_x;
    ball_y = next_y;
}

// Обновление платформ на основе наклона
void update_platforms() {
    float sensitivity = 0.0001f;
    platform_top_x += gyro_data.gyro_y * sensitivity;
    platform_bottom_x += gyro_data.gyro_x * sensitivity;

    // Ограничения по краям
    if (platform_top_x < 2) platform_top_x = 2;
    if (platform_top_x > 13) platform_top_x = 13;
    if (platform_bottom_x < 2) platform_bottom_x = 2;
    if (platform_bottom_x > 13) platform_bottom_x = 13;
}

// Задача чтения гироскопа
static void mpu6050_task() {
    while (true) {
        if (mpu6050_read_gyro(&gyro_data) == ESP_OK) {
            printf("GX=%d GY=%d GZ=%d\n", gyro_data.gyro_x, gyro_data.gyro_y, gyro_data.gyro_z);
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// Задача игры
static void game_task() {
    while (true) {
        update_ball();
        update_platforms();
        draw_ball();
        draw_platforms();

        // Отправка данных на LED
        rmt_transmit(led_chan, led_encoder, led_matrix, sizeof(led_matrix), &(rmt_transmit_config_t){.loop_count=0});
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

void app_main() {
    i2c_init();
    mpu6050_init();
    ws2812_init();

    xTaskCreate(mpu6050_task, "mpu6050_task", 4096, NULL, 2, NULL);
    xTaskCreate(game_task, "game_task", 4096, NULL, 2, NULL);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}