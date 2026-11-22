#include "audio.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include "mp3dec.h"

static const char *TAG = "audio";

#define RING_SIZE      (128 * 1024)   /* in PSRAM */
#define PREBUFFER      (32 * 1024)
#define HTTP_CHUNK     2048
#define IN_CAP         (MAINBUF_SIZE * 2)
#define OUT_SAMPLES    (MAX_NSAMP * MAX_NCHAN * MAX_NGRAN)

#define BIT_READER_DONE  BIT0
#define BIT_DECODER_DONE BIT1

typedef struct {
    char src[256];
    bool is_url;
    volatile bool stop;
    volatile bool eof;   /* il lettore ha finito (fine file o stream chiuso) */
    volatile bool err;   /* terminato per errore di rete */
    RingbufHandle_t rb;
} session_t;

typedef struct {
    enum { CMD_PLAY, CMD_STOP } type;
    bool is_url;
    char src[256];
} cmd_t;

static i2s_chan_handle_t s_tx;
static bool s_tx_enabled;
static QueueHandle_t s_cmd_q;
static EventGroupHandle_t s_done;
static session_t *s_sess;
static volatile audio_state_t s_state = AUDIO_IDLE;
static volatile int s_volume = 50;
static char s_current[256];   /* sorgente richiesta (vuota se fermo) */

/* ---------- I2S ---------- */

static void tx_set_enabled(bool on)
{
    if (on && !s_tx_enabled) {
        i2s_channel_enable(s_tx);
        s_tx_enabled = true;
    } else if (!on && s_tx_enabled) {
        i2s_channel_disable(s_tx);
        s_tx_enabled = false;
    }
}

static void tx_set_rate(uint32_t rate)
{
    bool was = s_tx_enabled;
    tx_set_enabled(false);
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    i2s_channel_reconfig_std_clock(s_tx, &clk);
    if (was) tx_set_enabled(true);
}

/* ---------- lettore (rete o file) ---------- */

static bool ring_push(session_t *s, const uint8_t *data, size_t len)
{
    while (!s->stop) {
        if (xRingbufferSend(s->rb, data, len, pdMS_TO_TICKS(200)) == pdTRUE) return true;
    }
    return false;
}

static void read_http(session_t *s)
{
    esp_http_client_config_t cfg = {
        .url = s->src,
        .timeout_ms = 4000,
        .buffer_size = 2048,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { ESP_LOGE(TAG, "esp_http_client_init fallita"); s->err = true; return; }

    int status = 0;
    for (int hop = 0; hop < 5 && !s->stop; hop++) {
        esp_err_t oe = esp_http_client_open(c, 0);
        if (oe != ESP_OK) { ESP_LOGE(TAG, "connessione fallita: %s", esp_err_to_name(oe)); s->err = true; goto out; }
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        if (status >= 300 && status < 400) {
            esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            continue;
        }
        break;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP status %d", status);
        s->err = true;
        goto out;
    }

    uint8_t *buf = malloc(HTTP_CHUNK);
    if (!buf) { s->err = true; goto out; }
    int idle = 0;
    while (!s->stop) {
        int n = esp_http_client_read(c, (char *)buf, HTTP_CHUNK);
        if (n > 0) {
            idle = 0;
            if (!ring_push(s, buf, n)) break;
        } else if (n == -ESP_ERR_HTTP_EAGAIN) {
            if (++idle > 5) { s->err = true; break; }   /* ~20 s senza dati */
        } else {
            ESP_LOGW(TAG, "lettura stream terminata (n=%d)", n);
            s->err = true;   /* stream chiuso o errore */
            break;
        }
    }
    free(buf);
out:
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
}

static void read_file(session_t *s)
{
    FILE *f = fopen(s->src, "rb");
    if (!f) { ESP_LOGE(TAG, "impossibile aprire %s (errno %d)", s->src, errno); s->err = true; return; }
    uint8_t *buf = malloc(HTTP_CHUNK);
    if (!buf) { fclose(f); s->err = true; return; }
    size_t n;
    while (!s->stop && (n = fread(buf, 1, HTTP_CHUNK, f)) > 0) {
        if (!ring_push(s, buf, n)) break;
    }
    free(buf);
    fclose(f);
}

static void reader_task(void *arg)
{
    session_t *s = arg;
    if (s->is_url) read_http(s); else read_file(s);
    s->eof = true;
    xEventGroupSetBits(s_done, BIT_READER_DONE);
    vTaskDeleteWithCaps(NULL);   /* i task creati con le capacita' si eliminano cosi' */
}

/* ---------- decoder ---------- */

static size_t ring_used(session_t *s)
{
    return RING_SIZE - xRingbufferGetCurFreeSize(s->rb);
}

static void decoder_task(void *arg)
{
    session_t *s = arg;
    HMP3Decoder dec = MP3InitDecoder();
    /* buffer in PSRAM: la RAM interna e' scarsa (i2s_channel_write copia nei DMA, quindi va bene) */
    uint8_t *in = heap_caps_malloc(IN_CAP, MALLOC_CAP_SPIRAM);
    int16_t *pcm = heap_caps_malloc(OUT_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    int16_t *st = heap_caps_malloc(OUT_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!dec || !in || !pcm || !st) {
        ESP_LOGE(TAG, "memoria insufficiente per il decoder (dec=%p in=%p pcm=%p st=%p)", dec, in, pcm, st);
        s->err = true;
        goto end;
    }

    /* prebuffer */
    s_state = AUDIO_BUFFERING;
    for (int i = 0; i < 300 && !s->stop && !s->eof && ring_used(s) < PREBUFFER; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    int have = 0;
    int rate = 0;
    while (!s->stop) {
        while (have < IN_CAP) {
            size_t got = 0;
            void *item = xRingbufferReceiveUpTo(s->rb, &got, pdMS_TO_TICKS(50), IN_CAP - have);
            if (!item) break;
            memcpy(in + have, item, got);
            vRingbufferReturnItem(s->rb, item);
            have += got;
        }
        if (have == 0 && s->eof) break;
        if (have < MAINBUF_SIZE && !s->eof) continue;   /* attende altri dati */

        int off = MP3FindSyncWord(in, have);
        if (off < 0) { have = 0; continue; }
        if (off > 0) { memmove(in, in + off, have - off); have -= off; }

        unsigned char *p = in;
        int left = have;
        int err = MP3Decode(dec, &p, &left, pcm, 0);
        int used = have - left;

        if (err == ERR_MP3_NONE) {
            MP3FrameInfo fi;
            MP3GetLastFrameInfo(dec, &fi);
            if (fi.samprate != rate && fi.samprate > 0) {
                rate = fi.samprate;
                tx_set_rate(rate);
            }
            tx_set_enabled(true);
            int frames = fi.outputSamps / (fi.nChans > 0 ? fi.nChans : 1);
            int gain = s_volume * s_volume * 256 / 10000;   /* Q8, curva quadratica */
            for (int i = 0; i < frames; i++) {
                int l = pcm[fi.nChans == 2 ? 2 * i : i];
                int r = pcm[fi.nChans == 2 ? 2 * i + 1 : i];
                st[2 * i] = (int16_t)((l * gain) >> 8);
                st[2 * i + 1] = (int16_t)((r * gain) >> 8);
            }
            size_t written = 0;
            i2s_channel_write(s_tx, st, frames * 2 * sizeof(int16_t), &written, 1000);
            if (!s->stop) s_state = AUDIO_PLAYING;
        } else if (used == 0 && have >= MAINBUF_SIZE) {
            used = 1;   /* dati corrotti: scarta un byte per non bloccarsi */
        }
        if (used > 0) {
            memmove(in, in + used, have - used);
            have -= used;
        }
    }

end:
    tx_set_enabled(false);
    ESP_LOGI(TAG, "fine riproduzione (stop=%d err=%d eof=%d)", s->stop, s->err, s->eof);
    if (!s->stop) s_state = s->err ? AUDIO_ERROR : AUDIO_IDLE;
    if (dec) MP3FreeDecoder(dec);
    free(in); free(pcm); free(st);
    xEventGroupSetBits(s_done, BIT_DECODER_DONE);
    vTaskDeleteWithCaps(NULL);   /* i task creati con le capacita' si eliminano cosi' */
}

/* ---------- controllo sessioni ---------- */

static void session_stop(void)
{
    if (!s_sess) return;
    s_sess->stop = true;
    xEventGroupWaitBits(s_done, BIT_READER_DONE | BIT_DECODER_DONE, pdTRUE, pdTRUE, pdMS_TO_TICKS(10000));
    vRingbufferDeleteWithCaps(s_sess->rb);
    free(s_sess);
    s_sess = NULL;
    s_state = AUDIO_IDLE;
}

static void session_start(const cmd_t *c)
{
    session_t *s = calloc(1, sizeof(*s));
    if (!s) { s_state = AUDIO_ERROR; return; }
    strlcpy(s->src, c->src, sizeof(s->src));
    s->is_url = c->is_url;
    s->rb = xRingbufferCreateWithCaps(RING_SIZE, RINGBUF_TYPE_BYTEBUF, MALLOC_CAP_SPIRAM);
    if (!s->rb) { free(s); s_state = AUDIO_ERROR; return; }
    ESP_LOGI(TAG, "avvio %s | RAM interna libera %u (blocco max %u), PSRAM libera %u", s->src,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    xEventGroupClearBits(s_done, BIT_READER_DONE | BIT_DECODER_DONE);
    s_sess = s;
    s_state = AUDIO_CONNECTING;
    /* gli stack stanno in PSRAM (RAM interna scarsa): questi task non scrivono mai sulla flash interna */
    xTaskCreateWithCaps(reader_task, "audio_rd", 10240, s, 5, NULL, MALLOC_CAP_SPIRAM);
    xTaskCreateWithCaps(decoder_task, "audio_dec", 8192, s, 6, NULL, MALLOC_CAP_SPIRAM);
}

static void control_task(void *arg)
{
    cmd_t c;
    for (;;) {
        if (xQueueReceive(s_cmd_q, &c, portMAX_DELAY) != pdTRUE) continue;
        session_stop();
        if (c.type == CMD_PLAY) session_start(&c);
    }
}

/* ---------- API ---------- */

esp_err_t audio_init(void)
{
    s_cmd_q = xQueueCreate(1, sizeof(cmd_t));
    s_done = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(s_cmd_q && s_done, ESP_ERR_NO_MEM, TAG, "alloc");

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    chan.auto_clear = true;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan, &s_tx, NULL), TAG, "i2s channel");

    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_PIN_I2S_BCLK,
            .ws = BOARD_PIN_I2S_LRC,
            .dout = BOARD_PIN_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
        },
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std), TAG, "i2s init");

    xTaskCreate(control_task, "audio_ctl", 4096, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t post_play(const char *src, bool is_url)
{
    ESP_RETURN_ON_FALSE(s_cmd_q && src && strlen(src) < sizeof(((cmd_t *)0)->src), ESP_ERR_INVALID_ARG, TAG, "arg");
    cmd_t c = {.type = CMD_PLAY, .is_url = is_url};
    strlcpy(c.src, src, sizeof(c.src));
    strlcpy(s_current, src, sizeof(s_current));
    s_state = AUDIO_CONNECTING;
    xQueueOverwrite(s_cmd_q, &c);
    return ESP_OK;
}

esp_err_t audio_play_url(const char *url) { return post_play(url, true); }
esp_err_t audio_play_file(const char *path) { return post_play(path, false); }

void audio_stop(void)
{
    if (!s_cmd_q) return;
    cmd_t c = {.type = CMD_STOP};
    s_current[0] = 0;
    s_state = AUDIO_IDLE;
    xQueueOverwrite(s_cmd_q, &c);
}

void audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    s_volume = percent;
}

int audio_get_volume(void) { return s_volume; }
audio_state_t audio_get_state(void) { return s_state; }
const char *audio_current_source(void) { return s_current[0] ? s_current : NULL; }

/* ---------- bip ---------- */

static volatile bool s_beeping;

static void beep_task(void *arg)
{
    if (s_state == AUDIO_IDLE && s_tx) {
        tx_set_rate(44100);
        tx_set_enabled(true);
        static int16_t buf[441 * 2];   /* 10 ms stereo */
        int gain = s_volume * s_volume * 256 / 10000;
        if (gain < 40) gain = 40;      /* sempre udibile */
        int amp = 9000 * gain / 256;
        for (int beep = 0; beep < 3 && s_state == AUDIO_IDLE; beep++) {
            for (int ms10 = 0; ms10 < 25; ms10++) {   /* 250 ms di tono a 1 kHz (onda quadra) */
                for (int i = 0; i < 441; i++) {
                    int16_t v = ((i / 22) & 1) ? amp : -amp;
                    buf[2 * i] = v;
                    buf[2 * i + 1] = v;
                }
                size_t w;
                i2s_channel_write(s_tx, buf, sizeof(buf), &w, 200);
            }
            memset(buf, 0, sizeof(buf));
            for (int ms10 = 0; ms10 < 15; ms10++) {   /* 150 ms di pausa */
                size_t w;
                i2s_channel_write(s_tx, buf, sizeof(buf), &w, 200);
            }
        }
        if (s_state == AUDIO_IDLE) tx_set_enabled(false);
    }
    s_beeping = false;
    vTaskDelete(NULL);
}

void audio_beep(void)
{
    if (s_beeping || s_state != AUDIO_IDLE) return;
    s_beeping = true;
    if (xTaskCreate(beep_task, "audio_beep", 4096, NULL, 4, NULL) != pdPASS) s_beeping = false;
}
