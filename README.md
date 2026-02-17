# Projeto PlatformIO - ESP32-S3 como Roteador Wi-Fi

Projeto para placa ESP32-S3-WROOM-1-N16R8 com:
- 16MB de flash
- 8MB de PSRAM (OPI)
- modo `STA + AP + NAPT` (compartilhamento de internet)
- USB CDC habilitado no boot (monitor serial)
- plataforma `pioarduino` (Arduino-ESP32 3.3.7)

## Estrutura

- `platformio.ini`: configuracao da placa e build
- `src/main.cpp`: firmware de roteador/repetidor Wi-Fi

## Como usar

1. Abra esta pasta no VS Code com extensao PlatformIO.
2. Conecte a placa via USB-C.
3. Edite em `src/main.cpp`:
   - `STA_SSID` e `STA_PASS` (rede com internet)
   - `AP_SSID` e `AP_PASS` (rede criada pela ESP32)
4. Compile: `PlatformIO: Build`
5. Grave: `PlatformIO: Upload`
6. Abra monitor serial: `PlatformIO: Monitor` (115200)

## Validacao esperada

No monitor serial devem aparecer mensagens como:
- `STA connected to uplink`
- `STA IP: ...`
- `NAPT enabled`
- `AP pronto: SSID=... IP=10.23.45.1`

Depois disso, conecte o celular/notebook no `AP_SSID` da ESP32 e teste navegacao.

## Observacoes

- A ESP32-S3 usa Wi-Fi 2.4 GHz.
- Em modo STA+AP, o canal do AP acompanha a rede STA.
- Taxa de transferencia e estabilidade sao inferiores a um roteador dedicado.
