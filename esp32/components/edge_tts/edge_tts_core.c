/* SPDX-License-Identifier: LGPL-3.0-only (see edge_gec.c) */
#include "edge_tts_core.h"
#include <string.h>

static size_t char_len(const char *s)
{
    unsigned char c = (unsigned char)*s;
    size_t n = c < 0xc0 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    for (size_t i = 1; i < n; i++) {
        if (((unsigned char)s[i] & 0xc0) != 0x80) {
            return i;   /* cut short: never step over the NUL */
        }
    }
    return n;
}

#define OPENING_MIN 50   /* bytes: some 3 s of speech, in which the rest arrives */

bool edge_tts_next_chunk(const char **text, char *out, size_t cap)
{
    const char *s = *text;
    while (*s && (unsigned char)*s <= ' ') {
        s++;
    }
    const char *cut = NULL;      /* where to go on from, had we to stop here */
    size_t o = 0, cut_o = 0;
    bool cut_is_sentence = false;
    while (*s) {
        size_t n = char_len(s);
        const char *from = s;
        switch (*s) {
        case '&': from = "&amp;"; break;
        case '<': from = "&lt;"; break;
        case '>': from = "&gt;"; break;
        default: if ((unsigned char)*s < ' ') from = " "; break;   /* not allowed in XML */
        }
        size_t w = from == s ? n : strlen(from);
        if (o + w + 1 > cap) {
            break;
        }
        memcpy(out + o, from, w);
        o += w;
        s += n;
        bool space = from[0] == ' ';
        bool sentence = space && o > 1 && strchr(".!?:;", out[o - 2]);
        if (space && (sentence || !cut_is_sentence)) {
            cut = s;
            cut_o = o;
            cut_is_sentence = sentence;
        }
    }
    if (*s && cut) {
        s = cut;
        o = cut_o;
    }
    out[o] = '\0';
    *text = s;
    return o > 0;
}

size_t edge_tts_opening(const char *text)
{
    size_t len = strlen(text);
    for (size_t i = OPENING_MIN; i + OPENING_MIN < len; i++) {
        if (text[i] == ' ' && strchr(".!?", text[i - 1])) {
            return i;
        }
    }
    return len;
}

void edge_tts_msg_begin(edge_tts_msg_t *m, bool binary)
{
    m->len = 0;
    m->binary = binary;
}

edge_tts_rx_t edge_tts_msg_feed(edge_tts_msg_t *m, const uint8_t *data, size_t len,
                                const uint8_t **mp3, size_t *mp3_len)
{
    *mp3 = NULL;
    *mp3_len = 0;
    size_t want = sizeof(m->head) - 1;   /* text: as much as fits, for its Path */
    while (len) {
        if (m->binary) {
            want = m->len < 2 ? 2 : 2 + ((size_t)m->head[0] << 8 | m->head[1]);
            if (want >= sizeof(m->head)) {
                return EDGE_TTS_BAD;
            }
        }
        if (m->len >= want) {
            break;
        }
        size_t n = want - m->len < len ? want - m->len : len;
        memcpy(m->head + m->len, data, n);
        m->len += n;
        data += n;
        len -= n;
    }
    m->head[m->len] = '\0';
    if (!m->binary) {
        return strstr((char *)m->head, "Path:turn.end") ? EDGE_TTS_END : EDGE_TTS_MORE;
    }
    if (len && strstr((char *)m->head + 2, "Path:audio\r\n")) {
        *mp3 = data;
        *mp3_len = len;
    }
    return EDGE_TTS_MORE;
}
