#include <string.h>
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "mqtt_client.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define WIFI_SSID    "NPITI-IoT"
#define WIFI_PASS    ""
#define MQTT_URI     "mqtt://10.7.221.254:1883"   // IP do broker MUDAR DEPENDENDO DA REDE
#define MQTT_TOPIC   "sala/notificacoes"
#define LED_GPIO     GPIO_NUM_8                   // LED onboard (ativo em nível baixo)

typedef struct {
    gpio_num_t pin;
    const char *code;   // payload enviado ao Node-RED
} button_t;

static const button_t buttons[] = {
    { GPIO_NUM_9, "1" },
    { GPIO_NUM_3, "2" },
    { GPIO_NUM_4, "3" },
};

#define N_BUTTONS (sizeof(buttons) / sizeof(buttons[0]))

static const char *TAG = "app";
static esp_mqtt_client_handle_t client;
static volatile bool mqtt_ok = false;

static void mqtt_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT conectado");
        mqtt_ok = true;
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT desconectado");
        mqtt_ok = false;
        break;
    default:
        break;
    }
}

static void wifi_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Wi-Fi caiu, reconectando...");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Wi-Fi OK, iniciando MQTT");
        esp_mqtt_client_start(client);   // só no 1º IP; reconexões o cliente MQTT faz sozinho
    }
}

static void send_event(const char *code)
{
    if (!mqtt_ok) {
        ESP_LOGW(TAG, "Sem MQTT, evento '%s' descartado", code);
        return;
    }
    int msg_id = esp_mqtt_client_publish(client, MQTT_TOPIC, code, 0, 2, 0);
    ESP_LOGI(TAG, "Evento '%s' publicado (msg_id=%d)", code, msg_id);

    gpio_set_level(LED_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(150));
    gpio_set_level(LED_GPIO, 1);
}

static void button_task(void *arg)
{
    uint8_t stable[N_BUTTONS] = {0};   // leituras consecutivas em nível baixo
    bool fired[N_BUTTONS] = {0};       // já disparou nesta pressão

    for (;;) {
        for (size_t i = 0; i < N_BUTTONS; i++) {
            if (gpio_get_level(buttons[i].pin) == 0) {
                if (stable[i] < 255) stable[i]++;
                if (stable[i] >= 3 && !fired[i]) {   // ~60 ms estável = debounce
                    fired[i] = true;
                    send_event(buttons[i].code);
                }
            } else {
                stable[i] = 0;
                fired[i] = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    gpio_reset_pin(LED_GPIO);
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_GPIO, 1);

    for (size_t i = 0; i < N_BUTTONS; i++) {
        gpio_reset_pin(buttons[i].pin);
        gpio_set_direction(buttons[i].pin, GPIO_MODE_INPUT);
        gpio_set_pull_mode(buttons[i].pin, GPIO_PULLUP_ONLY);
    }

    esp_mqtt_client_config_t mqtt_cfg = { .broker.address.uri = MQTT_URI };
    client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_handler, NULL);

    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_handler, NULL));

    wifi_config_t wc = { .sta = { .ssid = WIFI_SSID, .password = WIFI_PASS } };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    // esp_wifi_set_max_tx_power(34);   // descomente se o SuperMini perder sinal

    xTaskCreate(button_task, "buttons", 3072, NULL, 5, NULL);
}