# SPDX-License-Identifier: LGPL-3.0-only
"""The Edge read-aloud client's pure parts (components/edge_tts), run as they are on the host."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from host_sanitizers import sanitizer_flags  # noqa: E402

EDGE = Path(__file__).resolve().parents[1] / "components/edge_tts"

# generate_sec_ms_gec_v2(t) of edge-tts 7.4.2
GEC = {
    1700000000: "2CD23A2CA0B2595A-F3C846C370E05F9CC83ACC5F995C5F5D87A4D0F14CE8936A0F902E64099E38A2",
    1798000123: "E34A083DE9C21528-206EE26E9122C0E7BCAC71A0308AF76C228639BE8FC3CF947FB2F5A7D6D73292",
    2000000299: "498DEBEC091E9FBB-48F566F30D363EA955F305452BB7D7029DA9E2E43FF809AEEF3ACB5964B2A49B",
}

HARNESS = r'''
#include "edge_tts_core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void openings(void)
{
    const char *two = "Os golfinhos dormem com metade do cerebro acordada, sempre. Eles fazem isso para continuar subindo e respirar.";
    size_t n = edge_tts_opening(two);
    assert(two[n] == ' ' && two[n - 1] == '.' && !strncmp(two + n, " Eles", 5));
    assert(edge_tts_opening("Sim. Dois mais dois.") == 20);   /* short: all at once */
    assert(edge_tts_opening("") == 0);
    const char *tail = "Os golfinhos dormem com metade do cerebro acordada, sempre. Viu?";
    assert(edge_tts_opening(tail) == strlen(tail));
}

static void chunks(void)
{
    char out[32];
    const char *t = " Oi. Tudo bem com voc\xc3\xaa hoje? A & B < C\n";
    char all[128] = "";
    int n = 0;
    while (edge_tts_next_chunk(&t, out, sizeof(out))) {
        assert(strlen(out) < sizeof(out));
        strcat(all, out);
        n++;
    }
    assert(n == 2 && !strcmp(all, "Oi. Tudo bem com voc\xc3\xaa hoje? A &amp; B &lt; C "));
    /* No space to cut at: never inside a character or an entity. */
    char small[8];
    t = "\xc3\xa1\xc3\xa1\xc3\xa1\xc3\xa1&&";
    assert(edge_tts_next_chunk(&t, small, sizeof(small)) && !strcmp(small, "\xc3\xa1\xc3\xa1\xc3\xa1"));
    assert(edge_tts_next_chunk(&t, small, sizeof(small)) && !strcmp(small, "\xc3\xa1&amp;"));
    assert(edge_tts_next_chunk(&t, small, sizeof(small)) && !strcmp(small, "&amp;"));
    assert(!edge_tts_next_chunk(&t, small, sizeof(small)));
    t = " \n ";
    assert(!edge_tts_next_chunk(&t, small, sizeof(small)));
    t = "a\xc3";   /* cut-short UTF-8 at the end: no read past the NUL */
    assert(edge_tts_next_chunk(&t, small, sizeof(small)) && !*t);
}

static void messages(void)
{
    static const char head[] = "X-RequestId:1\r\nContent-Type:audio/mpeg\r\nPath:audio\r\n";
    uint8_t m[256];
    size_t hl = strlen(head), len = 2 + hl + 100;
    m[0] = hl >> 8;
    m[1] = hl & 0xff;
    memcpy(m + 2, head, hl);
    for (int i = 0; i < 100; i++) m[2 + hl + i] = (uint8_t)i;
    edge_tts_msg_t *s = malloc(sizeof(*s));
    const uint8_t *mp3;
    size_t n;
    for (size_t step = 1; step <= len; step++) {   /* however the network cuts it */
        uint8_t got[100];
        size_t g = 0;
        edge_tts_msg_begin(s, true);
        for (size_t at = 0; at < len; at += step) {
            assert(edge_tts_msg_feed(s, m + at, step < len - at ? step : len - at, &mp3, &n) == EDGE_TTS_MORE);
            assert(g + n <= sizeof(got));
            if (n) memcpy(got + g, mp3, n);
            g += n;
        }
        assert(g == 100 && !memcmp(got, m + 2 + hl, 100));
    }
    m[0] = 0xff;   /* a header longer than any real one */
    edge_tts_msg_begin(s, true);
    assert(edge_tts_msg_feed(s, m, len, &mp3, &n) == EDGE_TTS_BAD && !n);
    static const char end[] = "X-RequestId:1\r\nPath:turn.end\r\n\r\n{}";
    edge_tts_msg_begin(s, false);
    assert(edge_tts_msg_feed(s, (const uint8_t *)end, 20, &mp3, &n) == EDGE_TTS_MORE);
    assert(edge_tts_msg_feed(s, (const uint8_t *)end + 20, sizeof(end) - 21, &mp3, &n) == EDGE_TTS_END);
    free(s);
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        char out[82];
        edge_tts_sec_ms_gec(strtoull(argv[1], NULL, 10), out);
        puts(out);
        return 0;
    }
    chunks();
    openings();
    messages();
    return 0;
}
'''


class EdgeTtsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        main = Path(tmp.name) / "main.c"
        main.write_text(HARNESS)
        cls.binary = Path(tmp.name) / "edge_tts"
        built = subprocess.run([
            *shlex.split(os.environ.get("CC", "cc")), "-std=gnu11", "-Wall", "-Wextra", "-Werror", *sanitizer_flags(),
            "-Wno-deprecated-declarations", "-I", str(EDGE), str(main), str(EDGE / "edge_tts_core.c"),
            str(EDGE / "edge_gec.c"), "-o", str(cls.binary)], capture_output=True, text=True)
        if built.returncode:
            raise AssertionError(built.stdout + built.stderr)

    def test_text_chunks_and_message_parsing(self):
        subprocess.run([str(self.binary)], check=True)

    def test_sec_ms_gec_matches_edge_tts(self):
        for when, want in GEC.items():
            got = subprocess.run([str(self.binary), str(when)], check=True, capture_output=True, text=True)
            self.assertEqual(got.stdout.strip(), want)


if __name__ == "__main__":
    unittest.main()
