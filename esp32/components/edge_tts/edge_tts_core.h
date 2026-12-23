/* SPDX-License-Identifier: LGPL-3.0-only (see edge_gec.c) */
/* The parts of the Edge read-aloud client with no ESP-IDF in them, so the host
 * test runs them as they are (esp32/tests/test_edge_tts.py). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EDGE_TTS_CLIENT_TOKEN "6A5AA1D4EAFF4E9FB37E23D68491D6F4"   /* Edge's own, the same for everyone */

/* The value of Sec-MS-GEC at a Unix time: 81 characters and a NUL. */
void edge_tts_sec_ms_gec(uint64_t unix_seconds, char out[82]);

/* Moves the next piece of *text into `out` as XML text of under `cap` bytes,
 * cut after a sentence or at a space if it doesn't all fit, and advances
 * *text. False when nothing is left to say. */
bool edge_tts_next_chunk(const char **text, char *out, size_t cap);

/* The length of the first sentence, if it's worth saying while the rest is
 * made (a short text is heard sooner); otherwise all of the text. */
size_t edge_tts_opening(const char *text);

/* One WebSocket message as it arrives, in fragments of any size. A text
 * message is headers and a body; a binary one is a big-endian header length,
 * the headers, then MP3. */
typedef struct {
    uint8_t head[512];
    size_t len;         /* of head */
    bool binary;
} edge_tts_msg_t;

typedef enum { EDGE_TTS_MORE, EDGE_TTS_END, EDGE_TTS_BAD } edge_tts_rx_t;

/* Starts a message. */
void edge_tts_msg_begin(edge_tts_msg_t *m, bool binary);
/* Takes a fragment. *mp3 and *mp3_len are the audio in it (a slice of `data`, or
 * empty). END once the service has said the turn is over. */
edge_tts_rx_t edge_tts_msg_feed(edge_tts_msg_t *m, const uint8_t *data, size_t len,
                                const uint8_t **mp3, size_t *mp3_len);
