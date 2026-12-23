# SPDX-License-Identifier: LGPL-3.0-only
set(srcs)
if(CONFIG_MUSE_EDGE_TTS)
    set(srcs "edge_tts.c" "edge_tts_core.c" "edge_gec.c")
endif()
idf_component_register(SRCS ${srcs} INCLUDE_DIRS "."
                       PRIV_REQUIRES muse tcp_transport mbedtls esp_hw_support esp_netif esp_timer lwip)
