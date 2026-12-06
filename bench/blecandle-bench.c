#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "nrf.h"
#include "ble.h"
#include "nrf_sdm.h"
#include "nrf_soc.h"

#ifndef CANDLE_ROLE
#error "Use role 0 for coordinator, 1 for candle A, 2 for candle B"
#endif
#ifndef CANDLE_LED_PIN
#define CANDLE_LED_PIN 1
#endif
#ifndef CANDLE_LED_ACTIVE_LOW
#define CANDLE_LED_ACTIVE_LOW 0
#endif

enum { SERVICE = 0x2010, ENROLL = 0x2011, CONTROL = 0x2012, AIR = 0x2013 };
enum { SET_POWER = 4, SET_BRIGHTNESS = 8, SET_SPEED = 16, POWER_ON = 32, SET_FLICKER_RATE = 64 };
enum { SETTINGS_FLAGS = SET_POWER | SET_BRIGHTNESS | SET_SPEED | SET_FLICKER_RATE };
enum { HUB_LED_TARGET = 4 };
enum { BURST_US = 550000, ADV_LENGTH = 31, AUTH_BYTES = 5 };
static const ble_uuid128_t base = {{0x7d,0x20,0xa1,0xe4,0x43,0x8a,0x4e,0xec,0xb2,0x47,0x1a,0x0a,0,0,0x0f,0xff}};
static const char *const names[] = {"BLECandle Hub", "BLECandle A", "BLECandle B"};
static ble_gatts_char_handles_t enroll_handle;
static ble_gatts_char_handles_t control_handle;
static uint16_t connection = BLE_CONN_HANDLE_INVALID;
static uint8_t uuid_type;
static uint8_t group_key[16], cmac_subkey[16], session[3];
static uint16_t revision;
static bool enrolled, has_session, broadcasting;
static uint32_t elapsed_us, broadcast_end;
static bool power;
static uint8_t brightness = 75, speed = 50;
/* Tenths of a pronounced dip per ten seconds. */
static uint8_t flicker_rate = 3;
static volatile uint32_t fault_code;

static void led(bool on)
{
    if (on != CANDLE_LED_ACTIVE_LOW) NRF_GPIO->OUTSET = 1u << CANDLE_LED_PIN;
    else NRF_GPIO->OUTCLR = 1u << CANDLE_LED_PIN;
}

static void fatal(uint32_t code)
{
    fault_code = code;
    led(false);
    for (;;) __WFE();
}

static void check(uint32_t code)
{
    if (code != NRF_SUCCESS) fatal(code);
}

static void sd_fault(uint32_t id, uint32_t pc, uint32_t info)
{
    (void)pc;
    (void)info;
    fatal(id);
}

static uint32_t now_us(void)
{
    NRF_TIMER2->TASKS_CAPTURE[0] = 1;
    return NRF_TIMER2->CC[0];
}

static void aes(const uint8_t input[16], uint8_t output[16])
{
    nrf_ecb_hal_data_t block;
    memcpy(block.key, group_key, 16);
    memcpy(block.cleartext, input, 16);
    check(sd_ecb_block_encrypt(&block));
    memcpy(output, block.ciphertext, 16);
}

static void double_block(uint8_t block[16])
{
    const uint8_t carry = block[0] >> 7;
    for (unsigned i = 0; i < 15; ++i) {
        block[i] = (block[i] << 1) | (block[i + 1] >> 7);
    }
    block[15] = (block[15] << 1) ^ (carry ? 0x87 : 0);
}

static void enroll(const uint8_t *key)
{
    const uint8_t zero[16] = {0};
    memcpy(group_key, key, 16);
    aes(zero, cmac_subkey);
    double_block(cmac_subkey);
    double_block(cmac_subkey);
    enrolled = true;
    has_session = false;
    revision = 0;
    power = false;
    led(false);
}

static void tag(const uint8_t frame[8], uint8_t result[16])
{
    uint8_t block[16] = {0};
    memcpy(block, frame, 8);
    block[8] = 0x80;
    for (unsigned i = 0; i < 16; ++i) block[i] ^= cmac_subkey[i];
    aes(block, result);
}

static void new_session(void)
{
    uint8_t available = 0;
    while (available < sizeof session) check(sd_rand_application_bytes_available_get(&available));
    check(sd_rand_application_vector_get(session, sizeof session));
}

static void uuid_bytes(uint8_t *destination, uint16_t short_uuid)
{
    memcpy(destination, base.uuid128, 16);
    destination[12] = short_uuid & 255;
    destination[13] = short_uuid >> 8;
}

static void start_discovery(void)
{
    uint8_t data[31] = {2, BLE_GAP_AD_TYPE_FLAGS, BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE};
    const char *name = names[CANDLE_ROLE];
    size_t len = strlen(name);
    data[3] = (uint8_t)(1 + len);
    data[4] = BLE_GAP_AD_TYPE_COMPLETE_LOCAL_NAME;
    memcpy(data + 5, name, len);
    uint8_t response[18] = {17, BLE_GAP_AD_TYPE_128BIT_SERVICE_UUID_COMPLETE};
    uuid_bytes(response + 2, SERVICE);
    check(sd_ble_gap_adv_data_set(data, (uint8_t)(5 + len), response, sizeof response));
    const ble_gap_adv_params_t params = {.type = BLE_GAP_ADV_TYPE_ADV_IND, .interval = 240};
    check(sd_ble_gap_adv_start(&params));
}

static void end_broadcast(void)
{
    if (!broadcasting) return;
    check(sd_ble_gap_adv_stop());
    broadcasting = false;
}

static bool valid_settings(uint8_t flags, uint8_t level, uint8_t value)
{
    return (flags & SETTINGS_FLAGS) && !(flags & ~(SETTINGS_FLAGS | POWER_ON))
        && (flags & (SET_SPEED | SET_FLICKER_RATE)) != (SET_SPEED | SET_FLICKER_RATE)
        && level <= 100 && value <= 100;
}

static void apply_settings(uint8_t flags, uint8_t level, uint8_t value)
{
    if (flags & SET_POWER) power = !!(flags & POWER_ON);
    if (flags & SET_BRIGHTNESS) brightness = level;
    if (flags & SET_SPEED) speed = value;
    if (flags & SET_FLICKER_RATE) flicker_rate = value;
}

static void broadcast(const uint8_t *value)
{
    if (!enrolled || value[0] < 1 || value[0] > HUB_LED_TARGET
        || !valid_settings(value[1], value[2], value[3])) return;
    if (value[0] == HUB_LED_TARGET) {
        apply_settings(value[1], value[2], value[3]);
        return;
    }
    if (revision == UINT16_MAX) return;

    uint8_t ad[ADV_LENGTH] = {30, BLE_GAP_AD_TYPE_SERVICE_DATA_128BIT_UUID};
    uint8_t *frame = ad + 18;
    uuid_bytes(ad + 2, AIR);
    memcpy(frame, session, sizeof session);
    ++revision;
    frame[3] = revision & 255;
    frame[4] = revision >> 8;
    frame[5] = value[0] | value[1];
    frame[6] = value[2];
    frame[7] = value[3];
    uint8_t mac[16];
    tag(frame, mac);
    memcpy(frame + 8, mac, AUTH_BYTES);

    const uint8_t empty_response = 0;
    check(sd_ble_gap_adv_data_set(ad, sizeof ad, &empty_response, 0));
    if (!broadcasting) {
        const ble_gap_adv_params_t parameters = {
            .type = BLE_GAP_ADV_TYPE_ADV_NONCONN_IND, .interval = 160
        };
        check(sd_ble_gap_adv_start(&parameters));
        broadcasting = true;
    }
    broadcast_end = elapsed_us + BURST_US;
}

static void receive(const ble_gap_evt_adv_report_t *report)
{
    uint8_t expected[16], mac[16], difference = 0;
    const uint8_t *data = report->data;
    if (!enrolled || report->scan_rsp || report->dlen != ADV_LENGTH
        || data[0] != 30 || data[1] != BLE_GAP_AD_TYPE_SERVICE_DATA_128BIT_UUID) return;
    uuid_bytes(expected, AIR);
    if (memcmp(data + 2, expected, 16)) return;
    const uint8_t *frame = data + 18;
    if (!(frame[5] & CANDLE_ROLE)) return;
    const uint16_t seq = (uint16_t)(frame[3] | frame[4] << 8);
    if (!seq || seq <= revision || (has_session && memcmp(session, frame, sizeof session))) return;
    tag(frame, mac);
    for (unsigned i = 0; i < AUTH_BYTES; ++i) difference |= mac[i] ^ frame[8 + i];
    if (difference || !valid_settings(frame[5] & ~3u, frame[6], frame[7])) return;

    memcpy(session, frame, sizeof session);
    has_session = true;
    revision = seq;
    apply_settings(frame[5], frame[6], frame[7]);
}

static void add_write(uint16_t service, uint16_t id, uint16_t size, ble_gatts_char_handles_t *handle)
{
    uint8_t data[16] = {0};
    ble_gatts_char_md_t char_md = {0};
    char_md.char_props.write = 1;
    ble_gatts_attr_md_t attr_md = {0};
    BLE_GAP_CONN_SEC_MODE_SET_NO_ACCESS(&attr_md.read_perm);
    BLE_GAP_CONN_SEC_MODE_SET_ENC_NO_MITM(&attr_md.write_perm);
    attr_md.vloc = BLE_GATTS_VLOC_STACK;
    ble_uuid_t uuid = {.uuid = id, .type = uuid_type};
    const ble_gatts_attr_t attr = {
        .p_uuid = &uuid, .p_attr_md = &attr_md, .init_len = size, .max_len = size, .p_value = data
    };
    check(sd_ble_gatts_characteristic_add(service, &char_md, &attr, handle));
}

static void ble_init(void)
{
    check(sd_softdevice_enable(NULL, sd_fault));
    ble_enable_params_t config = {0};
    config.common_enable_params.vs_uuid_count = 1;
    config.gap_enable_params.periph_conn_count = 1;
    config.gatts_enable_params.attr_tab_size = 512;
    uint32_t ram = 0x20003000;
    check(sd_ble_enable(&config, &ram));
    check(sd_ble_uuid_vs_add(&base, &uuid_type));

    ble_gap_conn_sec_mode_t sec;
    BLE_GAP_CONN_SEC_MODE_SET_OPEN(&sec);
    const char *name = names[CANDLE_ROLE];
    check(sd_ble_gap_device_name_set(&sec, (const uint8_t *)name, (uint16_t)strlen(name)));
    const ble_uuid_t uuid = {.uuid = SERVICE, .type = uuid_type};
    uint16_t service;
    check(sd_ble_gatts_service_add(BLE_GATTS_SRVC_TYPE_PRIMARY, &uuid, &service));
    add_write(service, ENROLL, 16, &enroll_handle);
    if (CANDLE_ROLE == 0) add_write(service, CONTROL, 4, &control_handle);
    start_discovery();
    if (CANDLE_ROLE) {
        const ble_gap_scan_params_t scan = {.interval = 192, .window = 96};
        check(sd_ble_gap_scan_start(&scan));
    }
}

static void handle(const ble_evt_t *event)
{
    const ble_gap_evt_t *gap = &event->evt.gap_evt;
    switch (event->header.evt_id) {
    case BLE_GAP_EVT_CONNECTED:
        connection = gap->conn_handle;
        break;
    case BLE_GAP_EVT_DISCONNECTED:
        end_broadcast();
        connection = BLE_CONN_HANDLE_INVALID;
        start_discovery();
        break;
    case BLE_GAP_EVT_SEC_PARAMS_REQUEST: {
        const ble_gap_sec_params_t parameters = {.io_caps = BLE_GAP_IO_CAPS_NONE,
            .min_key_size = 16, .max_key_size = 16};
        check(sd_ble_gap_sec_params_reply(connection, BLE_GAP_SEC_STATUS_SUCCESS, &parameters, NULL));
        break;
    }
    case BLE_GATTS_EVT_SYS_ATTR_MISSING:
        check(sd_ble_gatts_sys_attr_set(connection, NULL, 0, 0));
        break;
    case BLE_GATTS_EVT_WRITE: {
        const ble_gatts_evt_write_t *write = &event->evt.gatts_evt.params.write;
        if (!enrolled && write->handle == enroll_handle.value_handle && write->len == 16 && !write->offset) {
            enroll(write->data);
            if (CANDLE_ROLE == 0) new_session();
        } else if (CANDLE_ROLE == 0 && write->handle == control_handle.value_handle
                   && write->len == 4 && !write->offset) {
            broadcast(write->data);
        }
        break;
    }
    case BLE_GAP_EVT_ADV_REPORT:
        if (CANDLE_ROLE) receive(&gap->params.adv_report);
        break;
    default:
        break;
    }
}

static uint32_t random_word(void)
{
    static uint32_t x = 123456789, y = 362436069, z = 521288629;
    static uint32_t w = 88675123u ^ (0x142bf391u * CANDLE_ROLE);
    const uint32_t t = x ^ (x << 11);
    x = y;
    y = z;
    z = w;
    w = (w ^ (w >> 19)) ^ (t ^ (t >> 8));
    return w;
}

static float random_fraction(void)
{
    return (random_word() >> 8) * (1.0f / 16777216.0f);
}

static float flicker_interval_ms(void)
{
    return (100000.0f / flicker_rate) * (0.65f + 0.7f * random_fraction());
}

/* Port of the tuned flicker demo, sampled on the same 10 ms schedule. */
static uint8_t flicker_step(void)
{
    static float drift, drift_target, drift_wait;
    static float shimmer, shimmer_target, shimmer_wait;
    static float gust, gust_target, gust_wait, gust_hold;
    static float dim_time = 55.0f;
    static uint8_t scheduled_rate;
    if (!power || !brightness) {
        scheduled_rate = 0;
        gust = gust_target = gust_hold = 0.0f;
        return 0;
    }
    if (scheduled_rate != flicker_rate) {
        scheduled_rate = flicker_rate;
        if (flicker_rate) gust_wait = flicker_interval_ms();
        else gust_hold = 0.0f;
    }

    const unsigned speed_byte = (speed * 255u + 50u) / 100u;
    const float time_scale = speed_byte <= 128 ? 0.5f + speed_byte / 256.0f
        : 1.0f + (speed_byte - 128) / 127.0f;
    const float dt = 10.0f * time_scale;
    drift_wait -= dt;
    if (drift_wait <= 0) {
        drift_target = 2.0f * random_fraction() - 1.0f;
        drift_wait += 180.0f + 500.0f * random_fraction();
    }
    shimmer_wait -= dt;
    if (shimmer_wait <= 0) {
        shimmer_target = 2.0f * random_fraction() - 1.0f;
        shimmer_wait += 40.0f + 80.0f * random_fraction();
    }
    gust_wait -= 10.0f;
    gust_hold -= dt;
    if (flicker_rate && gust_wait <= 0) {
        const uint32_t shape = random_word();
        const float onset = (shape & 0xffffu) / 65536.0f;
        gust_target = 0.28f + 0.27f * ((shape >> 16) / 65536.0f);
        dim_time = onset < 0.2f ? 55.0f : 110.0f + 125.0f * (onset - 0.2f);
        gust_hold = 120.0f + 140.0f * random_fraction() + 1.5f * (dim_time - 55.0f) + gust_wait * time_scale;
        gust_wait += flicker_interval_ms();
    }
    if (gust_hold <= 0) gust_target = 0;
    const float gust_time = gust_target > gust ? dim_time : 235.0f;
    drift += (drift_target - drift) * dt / (260.0f + dt);
    shimmer += (shimmer_target - shimmer) * dt / (28.0f + dt);
    gust += (gust_target - gust) * dt / (gust_time + dt);
    const unsigned maximum = (brightness * 255u + 50u) / 100u;
    return (uint8_t)(maximum * (0.88f + 0.025f * drift + 0.0045f * shimmer - gust) + 0.5f);
}

int main(void)
{
    led(false);
    NRF_GPIO->DIRSET = 1u << CANDLE_LED_PIN;
    NRF_TIMER2->MODE = TIMER_MODE_MODE_Timer;
    NRF_TIMER2->BITMODE = TIMER_BITMODE_BITMODE_16Bit;
    NRF_TIMER2->PRESCALER = 4;
    NRF_TIMER2->TASKS_START = 1;
    ble_init();

    uint32_t last = now_us(), pwm_time = 0, flicker_time = 0;
    uint8_t duty = 0;
    union { uint32_t align; uint8_t bytes[128]; } buffer;
    for (;;) {
        uint16_t length = sizeof buffer.bytes;
        const uint32_t error = sd_ble_evt_get(buffer.bytes, &length);
        if (error == NRF_SUCCESS) handle((const ble_evt_t *)buffer.bytes);
        else if (error != NRF_ERROR_NOT_FOUND) fatal(error);

        const uint32_t time = now_us();
        const uint32_t delta = (time - last) & 0xffff;
        last = time;
        elapsed_us += delta;
        if (broadcasting && (int32_t)(elapsed_us - broadcast_end) >= 0) end_broadcast();
        if (elapsed_us - flicker_time >= 10000) {
            flicker_time = elapsed_us;
            duty = flicker_step();
        }
        if (elapsed_us - pwm_time >= 2048) pwm_time = elapsed_us;
        led(duty && (elapsed_us - pwm_time < 8u * duty));
    }
}
