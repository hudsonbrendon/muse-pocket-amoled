/* SPDX-License-Identifier: LGPL-3.0-only (see edge_gec.c) */
/*
 * Spoken replies with the voices behind Microsoft Edge's "Read aloud": a
 * provider for muse_tts.h that needs no key and no server of your own.
 *
 * It isn't a documented API: it may change or stop at any time, and then
 * replies go back to captions. The text of each spoken reply is sent to
 * Microsoft. Off unless CONFIG_MUSE_EDGE_TTS is set.
 *
 * One task does all the network work, blocking; the Muse session only copies
 * bytes under a short lock. s.gen names the current request: start() and
 * cancel() move it on, and what an older one still brings is dropped.
 */
#include "edge_tts.h"
#include "edge_tts_core.h"
#include "muse_tts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "edge_tts";

#define HOST "speech.platform.bing.com"
#define EDGE_MAJOR "143"
#define EDGE_FULL "143.0.3650.75"
#define MP3_BYTES (256 * 1024)     /* 43 s at 48 kbit/s; past that the service waits for the speaker */
#define TEXT_BYTES 4096            /* the most the service takes in one request */
#define MSG_BYTES (TEXT_BYTES + 1024)
#define IO_BYTES 2048
#define CONNECT_MS 10000
#define STALL_MS 10000             /* no answer for this long: give up */
#define KEEP_MS 20000              /* the service hangs up on 30 s of silence */
#define TAIL_BYTES 3600            /* 0.6 s: most of the silence each answer ends in */
#define POLL_MS 100                /* how soon a cancelled request lets go */

static struct {
    SemaphoreHandle_t lock;
    StreamBufferHandle_t mp3;
    TaskHandle_t task;
    unsigned gen;
    char *text;                    /* the next request, for the task to take */
    char *buf;                     /* the task's own: MSG_BYTES */
    char *xml;                     /* and TEXT_BYTES */
    esp_transport_handle_t ssl, ws; /* its connection, if open */
    bool ready;                    /* prepare(): open one */
    uint8_t *tail;                 /* the last of the MP3, held back: TAIL_BYTES + IO_BYTES */
    size_t tail_len;
    muse_tts_state_t state;
} s;

static bool current(unsigned gen)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    bool yes = gen == s.gen;
    xSemaphoreGive(s.lock);
    return yes;
}

/* Hands MP3 to the session, waiting for room. False once the request is dropped. */
static bool push(unsigned gen, const uint8_t *data, size_t len)
{
    while (len) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        bool yes = gen == s.gen;
        size_t n = yes ? xStreamBufferSend(s.mp3, data, len, 0) : 0;
        xSemaphoreGive(s.lock);
        if (!yes) {
            return false;
        }
        data += n;
        len -= n;
        if (len) {
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        }
    }
    return true;
}

static void hex_id(char out[33])
{
    for (int i = 0; i < 4; i++) {
        snprintf(out + 8 * i, 9, "%08lx", (unsigned long)esp_random());
    }
}

static esp_transport_handle_t open_ws(esp_transport_handle_t ssl, char *buf, const char *id)
{
    char gec[82], muid[33];
    edge_tts_sec_ms_gec((uint64_t)time(NULL), gec);
    hex_id(muid);
    esp_transport_ssl_crt_bundle_attach(ssl, esp_crt_bundle_attach);
    esp_transport_handle_t ws = esp_transport_ws_init(ssl);
    if (!ws) {
        return NULL;
    }
    snprintf(buf, MSG_BYTES, "/consumer/speech/synthesize/readaloud/edge/v1?TrustedClientToken=" EDGE_TTS_CLIENT_TOKEN
             "&ConnectionId=%s&Sec-MS-GEC=%s&Sec-MS-GEC-Version=2-" EDGE_FULL, id, gec);
    esp_transport_ws_set_path(ws, buf);
    esp_transport_ws_set_user_agent(ws, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                                        "Chrome/" EDGE_MAJOR ".0.0.0 Safari/537.36 Edg/" EDGE_MAJOR ".0.0.0");
    snprintf(buf, MSG_BYTES, "Origin: chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold\r\nCookie: muid=%s;\r\n", muid);
    esp_transport_ws_set_headers(ws, buf);
    if (esp_transport_connect(ws, HOST, 443, CONNECT_MS) < 0) {
        ESP_LOGW(TAG, "can't connect (HTTP %d)", esp_transport_ws_get_upgrade_request_status(ws));
        esp_transport_destroy(ws);
        return NULL;
    }
    return ws;
}

static bool send_text(esp_transport_handle_t ws, char *msg, int len)
{
    return len > 0 && len < MSG_BYTES &&
           esp_transport_ws_send_raw(ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN, msg, len, STALL_MS) >= 0;
}

/* Hands MP3 on, all but the last TAIL_BYTES. */
static bool push_held(unsigned gen, const uint8_t *data, size_t len)
{
    memcpy(s.tail + s.tail_len, data, len);   /* len <= IO_BYTES: one read */
    s.tail_len += len;
    if (s.tail_len <= TAIL_BYTES) {
        return true;
    }
    size_t n = s.tail_len - TAIL_BYTES;
    if (!push(gen, s.tail, n)) {
        return false;
    }
    memmove(s.tail, s.tail + n, TAIL_BYTES);
    s.tail_len = TAIL_BYTES;
    return true;
}

/* Reads the answer to one request into the MP3 buffer, to its end. If more
 * speech follows, without the silence it ends in. */
static bool receive(unsigned gen, esp_transport_handle_t ws, char *buf, bool more, bool *any)
{
    s.tail_len = 0;
    edge_tts_msg_t msg;
    edge_tts_msg_begin(&msg, false);
    int frame_left = 0;
    TickType_t last = xTaskGetTickCount();
    while (current(gen)) {
        int n = esp_transport_read(ws, buf, IO_BYTES, POLL_MS);
        if (n < 0) {
            ESP_LOGW(TAG, "connection lost");
            return false;
        }
        if (n == 0) {   /* nothing yet, or a control frame the transport answered */
            if (xTaskGetTickCount() - last > pdMS_TO_TICKS(STALL_MS)) {
                ESP_LOGW(TAG, "no answer");
                return false;
            }
            continue;
        }
        if (frame_left <= 0) {
            frame_left = esp_transport_ws_get_read_payload_len(ws);
            ws_transport_opcodes_t op = esp_transport_ws_get_read_opcode(ws);
            if (op != WS_TRANSPORT_OPCODES_CONT) {
                edge_tts_msg_begin(&msg, op == WS_TRANSPORT_OPCODES_BINARY);
            }
        }
        frame_left -= n;
        const uint8_t *mp3;
        size_t mp3_len;
        edge_tts_rx_t rx = edge_tts_msg_feed(&msg, (const uint8_t *)buf, n, &mp3, &mp3_len);
        if (rx == EDGE_TTS_END) {
            return *any && (more || push(gen, s.tail, s.tail_len));
        }
        if (rx == EDGE_TTS_BAD || !push_held(gen, mp3, mp3_len)) {
            return false;
        }
        *any = *any || mp3_len;
        last = xTaskGetTickCount();   /* after push(): waiting for the speaker is no stall */
    }
    return false;
}

static void hang_up(void)
{
    if (s.ws) {
        esp_transport_close(s.ws);
        esp_transport_destroy(s.ws);
        s.ws = NULL;
    }
    if (s.ssl) {
        esp_transport_destroy(s.ssl);
        s.ssl = NULL;
    }
}

static void date_now(char *out, size_t len)
{
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(out, len, "%a %b %d %Y %H:%M:%S GMT+0000 (Coordinated Universal Time)", &tm);
}

/* Connects, and says what audio is wanted: all that comes before the text. */
static bool dial(void)
{
    char id[33], date[72];
    hang_up();
    int64_t t0 = esp_timer_get_time();
    hex_id(id);
    s.ssl = esp_transport_ssl_init();
    s.ws = s.ssl ? open_ws(s.ssl, s.buf, id) : NULL;
    if (s.ws) {
        date_now(date, sizeof(date));
        if (send_text(s.ws, s.buf, snprintf(s.buf, MSG_BYTES,
                "X-Timestamp:%s\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n"
                "{\"context\":{\"synthesis\":{\"audio\":{\"metadataoptions\":{\"sentenceBoundaryEnabled\":\"false\","
                "\"wordBoundaryEnabled\":\"false\"},\"outputFormat\":\"audio-24khz-48kbitrate-mono-mp3\"}}}}\r\n", date))) {
            ESP_LOGI(TAG, "connected in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
            return true;
        }
    }
    hang_up();
    return false;
}

static bool say(unsigned gen, bool more, bool *any)
{
    char id[33], date[72];
    hex_id(id);
    date_now(date, sizeof(date));
    return send_text(s.ws, s.buf, snprintf(s.buf, MSG_BYTES,
                "X-RequestId:%s\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:%sZ\r\nPath:ssml\r\n\r\n"
                "<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'><voice name='%s'>"
                "<prosody pitch='+0Hz' rate='%+d%%' volume='+0%%'>%s</prosody></voice></speak>",
                id, date, CONFIG_MUSE_EDGE_TTS_VOICE, CONFIG_MUSE_EDGE_TTS_RATE, s.xml)) &&
           receive(gen, s.ws, s.buf, more, any);
}

/* Speaks s.xml on the open connection. The service may have dropped one that
 * waited: if it brought nothing, once more on a new one. */
static bool speak_chunk(unsigned gen, bool more)
{
    bool waited = s.ws != NULL, any = false;
    bool ok = (waited || dial()) && say(gen, more, &any);
    if (!ok && waited && !any && current(gen)) {
        ok = dial() && say(gen, more, &any);
    }
    if (!ok) {
        hang_up();   /* the rest of an answer may still be on its way */
    }
    return ok;
}

/* The service checks the time in its token, and a community pairing never
 * sets the clock. SNTP needs lwIP, which starts after this task. */
static void set_clock(void)
{
    esp_netif_t *netif;
    while (!(netif = esp_netif_get_default_netif()) || !esp_netif_is_netif_up(netif)) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (!esp_sntp_enabled()) {
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_HOMEHUB_SNTP_SERVER);
        esp_err_t err = esp_netif_sntp_init(&cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "SNTP: %s; replies stay text", esp_err_to_name(err));
        }
    }
}

static void tts_task(void *arg)
{
    (void)arg;
    set_clock();
    for (;;) {
        if (!ulTaskNotifyTake(pdTRUE, s.ws ? pdMS_TO_TICKS(KEEP_MS) : portMAX_DELAY)) {
            hang_up();
            continue;
        }
        xSemaphoreTake(s.lock, portMAX_DELAY);
        unsigned gen = s.gen;
        char *text = s.text;
        s.text = NULL;
        bool ready = s.ready;
        s.ready = false;
        xSemaphoreGive(s.lock);
        if (!text) {
            if (ready) {
                dial();
            }
            continue;
        }
        /* The first sentence alone, then the rest while it's heard. */
        size_t opening = edge_tts_opening(text);
        char *parts[] = { text, text + opening };
        bool ok = true;
        if (text[opening]) {
            text[opening] = '\0';
            parts[1]++;
        }
        for (int i = 0; i < 2; i++) {
            const char *rest = parts[i];
            while (ok && edge_tts_next_chunk(&rest, s.xml, TEXT_BYTES)) {
                ok = speak_chunk(gen, *rest || (i == 0 && *parts[1]));
            }
        }
        xSemaphoreTake(s.lock, portMAX_DELAY);
        if (gen == s.gen) {
            s.state = ok ? MUSE_TTS_DONE : MUSE_TTS_FAILED;
        }
        xSemaphoreGive(s.lock);
        free(text);
    }
}

/* With the lock held: whatever was being said no longer is. */
static void drop(char *next, muse_tts_state_t state)
{
    s.gen++;
    free(s.text);
    s.text = next;
    s.state = state;
    xStreamBufferReset(s.mp3);
}

static bool tts_start(const char *text)
{
    if (time(NULL) < 1700000000) {
        ESP_LOGW(TAG, "clock not set yet: showing the reply instead");
        return false;
    }
    size_t n = strlen(text) + 1;
    char *copy = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!copy) {
        return false;
    }
    memcpy(copy, text, n);
    xSemaphoreTake(s.lock, portMAX_DELAY);
    drop(copy, MUSE_TTS_RUNNING);
    xSemaphoreGive(s.lock);
    xTaskNotifyGive(s.task);
    return true;
}

static void tts_prepare(void)
{
    if (time(NULL) < 1700000000) {
        return;
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.ready = true;
    xSemaphoreGive(s.lock);
    xTaskNotifyGive(s.task);
}

static size_t tts_read(uint8_t *out, size_t len)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    size_t n = xStreamBufferReceive(s.mp3, out, len, 0);
    xSemaphoreGive(s.lock);
    return n;
}

static muse_tts_state_t tts_state(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    muse_tts_state_t state = s.state;
    xSemaphoreGive(s.lock);
    return state;
}

static void tts_cancel(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    drop(NULL, MUSE_TTS_IDLE);
    xSemaphoreGive(s.lock);
}

void edge_tts_start(void)
{
    static const muse_tts_provider_t provider = {
        .start = tts_start, .read = tts_read, .state = tts_state, .cancel = tts_cancel,
        .prepare = tts_prepare,
    };
    s.lock = xSemaphoreCreateMutex();
    s.mp3 = xStreamBufferCreateWithCaps(MP3_BYTES, 1, MALLOC_CAP_SPIRAM);
    s.buf = heap_caps_malloc(MSG_BYTES, MALLOC_CAP_SPIRAM);
    s.xml = heap_caps_malloc(TEXT_BYTES, MALLOC_CAP_SPIRAM);
    s.tail = heap_caps_malloc(TAIL_BYTES + IO_BYTES, MALLOC_CAP_SPIRAM);
    /* The stack is in PSRAM too: this task never touches flash. */
    if (!s.lock || !s.mp3 || !s.buf || !s.xml || !s.tail ||
        xTaskCreateWithCaps(tts_task, "edge_tts", 8192, NULL, 4, &s.task, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no memory: replies stay text");
        return;   /* once at startup, and nothing else will fit either: no cleanup */
    }
    muse_tts_set_provider(&provider);
    ESP_LOGI(TAG, "replies spoken by %s", CONFIG_MUSE_EDGE_TTS_VOICE);
}
