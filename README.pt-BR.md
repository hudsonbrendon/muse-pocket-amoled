# Muse Pocket: um Muse de bolso na Waveshare ESP32-S3-Touch-AMOLED-1.8

**[In English](README.md)**

Fork do [Muse Gadget SDK](https://github.com/facebookincubator/muse-gadget-sdk), da Meta, que transforma
esta placa com tela AMOLED de toque de 1,8" (também vendida pela SpotPear como "AMOLED-1.8") num Muse de
bolso: segure a tela, fale e ouça a resposta. A placa fala com o Muse pelo próprio Wi-Fi, sem celular nem
computador conectado.

É um projeto pessoal. Não é feito, mantido nem endossado pela Meta, e não é um produto dela.

> **Situação:** gravado em uma placa V2 (tela CO5300, toque CST820). Ela inicia, os controladores da tela e do
> toque são detectados, ela se anuncia para o pareamento, o microfone capta um tom do alto-falante e o
> acelerômetro lê cerca de 1 g parada. Ainda não foram testados o pareamento, uma conversa, as respostas
> faladas na placa, o uso do toque e os gestos de movimento, nem uma placa V1 (SH8601, FT3168).

O que este fork acrescenta, tudo na compilação com `MUSE_POCKET=1`:

- **Respostas faladas.** O SDK mostra as respostas em legenda; aqui elas também são faladas, com as vozes do
  "Ler em voz alta" do Microsoft Edge. Não precisa de chave, mas não é uma API documentada e pode parar de
  funcionar. **O texto de cada resposta falada é enviado à Microsoft.** Use `CONFIG_MUSE_EDGE_TTS=n` para ficar
  só com a legenda.
- **Segurar a tela para falar**, além do botão BOOT.
- **Levantar para acordar e virar para silenciar**, desligados até você ativar em Configurações > Tela.
- **Português do Brasil** nas telas e legendas.
- O avatar do seu Muse, a última resposta a um deslize e o Wi-Fi configurado por QR code.

## Compilar e gravar

1. Instale o [ESP-IDF v6.0.3](https://docs.espressif.com/projects/esp-idf/en/v6.0.3/esp32s3/get-started/) em
   `~/esp/esp-idf-v6.0.3`, para `esp32s3`.
2. Leia os [termos do SDK](https://gadgets.muse.ai/sdk-terms) e gere o seu
   [token](https://gadgets.muse.ai/settings/sdk-tokens). Ele não pode ir para o repositório, e uma compilação
   feita com ele não deve ser compartilhada:

   ```sh
   mkdir -p ~/.config/muse-gadgets && chmod 700 ~/.config/muse-gadgets
   (umask 077; echo 'CONFIG_GADGET_SDK_TOKEN="mgst_..."' > ~/.config/muse-gadgets/sdkconfig.sdk_token)
   ```

3. Faça backup do firmware de fábrica, compile e grave:

   ```sh
   cd esp32
   python tools/flash_backup.py amoled18 --chip esp32s3 -p PORTA -b 460800 0 0x1000000
   MUSE_POCKET=1 tools/muse/board.sh build s3-18
   MUSE_POCKET=1 tools/muse/board.sh flash s3-18
   ```

4. No app do Muse, abra Settings > Devices, ligue **Allow community devices** em Developer mode, adicione
   `MuseGadget-XXXXXX` e confirme na placa com o BOOT. O Wi-Fi precisa ser de 2,4 GHz.

Para falar, segure a tela ou o BOOT; solte para enviar.

## Licença

Apache 2.0, como o SDK, com as exceções listadas no [README.md](README.md#license). O componente
`esp32/components/edge_tts` é LGPL-3.0. A licença Apache não cobre o avatar Jollybot.
