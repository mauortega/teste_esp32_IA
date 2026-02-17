#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <cctype>
#include <cstring>

#if __has_include("esp_wifi_ap_get_sta_list.h")
#include "esp_wifi_ap_get_sta_list.h"
#define HAS_STA_IP_LIST 1
#else
#define HAS_STA_IP_LIST 0
#endif

#if __has_include("lwip/lwip_napt.h")
#include "lwip/lwip_napt.h"
#define HAS_LWIP_NAPT 1
#else
#define HAS_LWIP_NAPT 0
#endif

#if defined(ESP_ARDUINO_VERSION_MAJOR) && (ESP_ARDUINO_VERSION_MAJOR >= 3)
#define HAS_WIFI_AP_CLASS 1
#else
#define HAS_WIFI_AP_CLASS 0
#endif

#if HAS_LWIP_NAPT && defined(IP_FORWARD) && defined(IP_NAPT) && IP_FORWARD && IP_NAPT
#define HAS_LEGACY_NAPT 1
#else
#define HAS_LEGACY_NAPT 0
#endif

// Wi-Fi de entrada (internet que sera compartilhada)
static const char *STA_SSID = "SEU_WIFI_2G";
static const char *STA_PASS = "SUA_SENHA_WIFI";

// Wi-Fi criado pela ESP32 (rede para clientes)
static const char *AP_SSID = "ESP32-Roteador";
static const char *AP_PASS = "SENHA_AP_123";  // minimo 8 caracteres

static const IPAddress AP_IP(10, 23, 45, 1);
static const IPAddress AP_MASK(255, 255, 255, 0);
#if HAS_WIFI_AP_CLASS
static const IPAddress AP_LEASE_START(10, 23, 45, 10);
static const IPAddress AP_DNS(1, 1, 1, 1);
#endif

static unsigned long lastReconnectMs = 0;
static unsigned long lastClientDumpMs = 0;
static bool naptEnabled = false;
static bool staWasConnected = false;
static bool printedTroubleshoot = false;
static uint8_t lastApCount = 255;
static char usbCmdBuffer[64];
static size_t usbCmdLen = 0;
static char uartCmdBuffer[64];
static size_t uartCmdLen = 0;

void logLine(const String &msg) {
  Serial.println(msg);
  Serial0.println(msg);
}

template <typename... Args>
void logf(const char *fmt, Args... args) {
  char buffer[192];
  snprintf(buffer, sizeof(buffer), fmt, args...);
  Serial.println(buffer);
  Serial0.println(buffer);
}

void macToString(const uint8_t *mac, char *out, size_t outLen) {
  snprintf(out, outLen, "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void dumpConnectedClients() {
  wifi_sta_list_t staList;
  memset(&staList, 0, sizeof(staList));
  esp_err_t err = esp_wifi_ap_get_sta_list(&staList);
  if (err != ESP_OK) {
    logf("Falha ao obter lista de clientes (erro=%d).", static_cast<int>(err));
    return;
  }

  if (staList.num == 0) {
    logLine("AP sem clientes conectados.");
    return;
  }

#if HAS_STA_IP_LIST
  wifi_sta_mac_ip_list_t staIpList;
  memset(&staIpList, 0, sizeof(staIpList));
  err = esp_wifi_ap_get_sta_list_with_ip(&staList, &staIpList);
  if (err != ESP_OK) {
    logf("Falha ao obter IP dos clientes (erro=%d).", static_cast<int>(err));
  }

  const int num = (err == ESP_OK) ? staIpList.num : staList.num;
  for (int i = 0; i < num; ++i) {
    char macStr[18];
    if (err == ESP_OK) {
      macToString(staIpList.sta[i].mac, macStr, sizeof(macStr));
      IPAddress ip(staIpList.sta[i].ip.addr);
      logf("Cliente %d | Nome: N/D | IP: %s | MAC: %s", i + 1, ip.toString().c_str(), macStr);
    } else {
      macToString(staList.sta[i].mac, macStr, sizeof(macStr));
      logf("Cliente %d | Nome: N/D | IP: N/D | MAC: %s", i + 1, macStr);
    }
  }
#else
  for (int i = 0; i < staList.num; ++i) {
    char macStr[18];
    macToString(staList.sta[i].mac, macStr, sizeof(macStr));
    logf("Cliente %d | Nome: N/D | IP: N/D | MAC: %s", i + 1, macStr);
  }
#endif
}

IPAddress apLocalIp() {
#if HAS_WIFI_AP_CLASS
  return WiFi.AP.localIP();
#else
  return WiFi.softAPIP();
#endif
}

uint8_t apStationCount() {
#if HAS_WIFI_AP_CLASS
  return WiFi.AP.stationCount();
#else
  return WiFi.softAPgetStationNum();
#endif
}

bool staIsConnected() {
#if HAS_WIFI_AP_CLASS
  return WiFi.STA.connected();
#else
  return WiFi.status() == WL_CONNECTED;
#endif
}

void printRuntimeStatus() {
  const bool staConnected = staIsConnected();
  logf("Uptime: %lus | STA=%s | AP clients=%u | RSSI=%d | Heap=%u",
       millis() / 1000UL,
       staConnected ? "UP" : "DOWN",
       apStationCount(),
       WiFi.RSSI(),
       ESP.getFreeHeap());
}

bool equalsIgnoreCase(const char *lhs, const char *rhs) {
  while (*lhs != '\0' && *rhs != '\0') {
    if (std::tolower(static_cast<unsigned char>(*lhs)) !=
        std::tolower(static_cast<unsigned char>(*rhs))) {
      return false;
    }
    ++lhs;
    ++rhs;
  }
  return *lhs == '\0' && *rhs == '\0';
}

void handleSerialCommand(const char *cmd) {
  if (cmd[0] == '\0') {
    return;
  }

  if (equalsIgnoreCase(cmd, "status") || equalsIgnoreCase(cmd, "uptime")) {
    printRuntimeStatus();
    return;
  }

  if (equalsIgnoreCase(cmd, "clients")) {
    dumpConnectedClients();
    return;
  }

  if (equalsIgnoreCase(cmd, "help") || strcmp(cmd, "?") == 0) {
    logLine("Comandos: status | clients | help");
    return;
  }

  logf("Comando desconhecido: %s", cmd);
  logLine("Use: status | clients | help");
}

void pollSerialCommands(Stream &port, char *buffer, size_t &len, size_t maxLen) {
  while (port.available() > 0) {
    const char ch = static_cast<char>(port.read());

    if (ch == '\r') {
      continue;
    }

    if (ch == '\n') {
      buffer[len] = '\0';
      handleSerialCommand(buffer);
      len = 0;
      continue;
    }

    if (len < maxLen - 1) {
      buffer[len++] = ch;
    }
  }
}

bool setNapt(bool enable) {
#if HAS_WIFI_AP_CLASS
  return WiFi.AP.enableNAPT(enable);
#elif HAS_LEGACY_NAPT
  const u32_t apAddr = static_cast<u32_t>(apLocalIp());
  ip_napt_enable(apAddr, enable ? 1 : 0);
  ip_napt_enable_no(1, enable ? 1 : 0);
  return true;
#else
  (void)enable;
  return false;
#endif
}

void applyPerformanceMode() {
  if (WiFi.setTxPower(WIFI_POWER_19_5dBm)) {
    logLine("Modo desempenho: TX power = 19.5 dBm.");
  } else {
    logLine("Modo desempenho: falha ao ajustar TX power.");
  }

  esp_err_t err = esp_wifi_set_ps(WIFI_PS_NONE);
  if (err == ESP_OK) {
    logLine("Modo desempenho: power save do radio desativado.");
  } else {
    logf("Modo desempenho: falha ao desativar power save (erro=%d).", static_cast<int>(err));
  }

  err = esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT40);
  if (err == ESP_OK) {
    logLine("Modo desempenho: STA em HT40.");
  } else {
    logf("Modo desempenho: STA HT40 indisponivel (erro=%d), usando HT20.", static_cast<int>(err));
    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20);
  }

  err = esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT40);
  if (err == ESP_OK) {
    logLine("Modo desempenho: AP em HT40.");
  } else {
    logf("Modo desempenho: AP HT40 indisponivel (erro=%d), usando HT20.", static_cast<int>(err));
    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
  }

  const uint8_t protocolBgn = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
  err = esp_wifi_set_protocol(WIFI_IF_STA, protocolBgn);
  if (err != ESP_OK) {
    logf("Modo desempenho: falha ao fixar protocolo STA (erro=%d).", static_cast<int>(err));
  }

  err = esp_wifi_set_protocol(WIFI_IF_AP, protocolBgn);
  if (err != ESP_OK) {
    logf("Modo desempenho: falha ao fixar protocolo AP (erro=%d).", static_cast<int>(err));
  }
}

void printHeader() {
  logLine("");
  logLine("=== ESP32 Wi-Fi Router (STA + AP + NAPT) ===");
  logf("Chip: %s | Rev: %d | CPU: %u MHz", ESP.getChipModel(), ESP.getChipRevision(), ESP.getCpuFreqMHz());
  logf("Flash: %u bytes | PSRAM: %u bytes", ESP.getFlashChipSize(), ESP.getPsramSize());
#if defined(ESP_ARDUINO_VERSION_MAJOR)
  logf("Arduino-ESP32 core: %u.%u.%u", ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
#endif
  logf("STA SSID: %s", STA_SSID);
  logf("AP SSID: %s", AP_SSID);
  logf("AP IP: %s", AP_IP.toString().c_str());
#if HAS_WIFI_AP_CLASS
  logLine("NAT path: WiFi.AP.enableNAPT");
#elif HAS_LEGACY_NAPT
  logLine("NAT path: lwIP ip_napt_enable");
#else
  logLine("NAT path: indisponivel neste build");
#endif
  if (String(STA_SSID).indexOf("5G") >= 0 || String(STA_SSID).indexOf("5g") >= 0) {
    logLine("Aviso: ESP32-S3 suporta apenas Wi-Fi 2.4GHz. Use SSID 2.4G.");
  }
  logLine("===============================");
}

bool startRouter() {
  if (strlen(AP_PASS) < 8) {
    logLine("Erro: AP_PASS precisa ter no minimo 8 caracteres.");
    return false;
  }
  if (strcmp(STA_SSID, "SEU_WIFI") == 0) {
    logLine("Erro: defina STA_SSID e STA_PASS em src/main.cpp.");
    return false;
  }

#if HAS_WIFI_AP_CLASS
  WiFi.mode(WIFI_MODE_APSTA);
  if (!WiFi.AP.begin()) {
    logLine("Falha ao iniciar interface AP.");
    return false;
  }
  if (!WiFi.AP.config(AP_IP, AP_IP, AP_MASK, AP_LEASE_START, AP_DNS)) {
    logLine("Falha ao configurar IP da rede AP.");
    return false;
  }
  if (!WiFi.AP.create(AP_SSID, AP_PASS)) {
    logLine("Falha ao criar rede AP.");
    return false;
  }
  if (!WiFi.AP.waitStatusBits(ESP_NETIF_STARTED_BIT, 2000)) {
    logLine("Falha ao aguardar AP iniciar.");
    return false;
  }
#else
  WiFi.mode(WIFI_AP_STA);
  if (!WiFi.softAPConfig(AP_IP, AP_IP, AP_MASK)) {
    logLine("Falha ao configurar IP do AP.");
    return false;
  }
  if (!WiFi.softAP(AP_SSID, AP_PASS)) {
    logLine("Falha ao iniciar AP.");
    return false;
  }
#endif

  logf("AP pronto: SSID=%s IP=%s", AP_SSID, apLocalIp().toString().c_str());
  applyPerformanceMode();
  WiFi.begin(STA_SSID, STA_PASS);
  logLine("Conectando STA no Wi-Fi de internet...");
  return true;
}

void setup() {
  Serial.begin(115200);
  Serial0.begin(115200);
  delay(1200);

  printHeader();
  WiFi.setSleep(false);

  if (!startRouter()) {
    logLine("Router nao inicializado. Verifique configuracao.");
  } else {
    logLine("Router inicializado. Conecte clientes no AP da ESP32.");
    logLine("Comandos seriais: status | clients | help");
  }
}

void loop() {
  pollSerialCommands(Serial, usbCmdBuffer, usbCmdLen, sizeof(usbCmdBuffer));
  pollSerialCommands(Serial0, uartCmdBuffer, uartCmdLen, sizeof(uartCmdBuffer));

  const bool staConnected = staIsConnected();
  const uint8_t apCount = apStationCount();

  if (staConnected && !staWasConnected) {
    logf("STA conectou. IP: %s", WiFi.localIP().toString().c_str());
    naptEnabled = setNapt(true);
    if (naptEnabled) {
      logLine("NAPT habilitado.");
    } else {
      logLine("NAPT indisponivel neste core/build.");
    }
  }

  if (!staConnected && staWasConnected) {
    logLine("STA desconectou.");
    if (naptEnabled) {
      setNapt(false);
      naptEnabled = false;
    }
  }

  staWasConnected = staConnected;

  if (apCount != lastApCount) {
    lastApCount = apCount;
    logf("Mudanca de clientes no AP: %u conectado(s).", apCount);
    dumpConnectedClients();
  }

  if (!staConnected && millis() - lastReconnectMs >= 10000) {
    lastReconnectMs = millis();
    WiFi.reconnect();
    logLine("Tentando reconectar STA...");
  }

  if (!staConnected && !printedTroubleshoot && millis() > 30000) {
    printedTroubleshoot = true;
    logf("Diagnostico: STA nao conectou no SSID '%s'.", STA_SSID);
    logLine("Verifique: 1) rede 2.4GHz 2) senha correta 3) WPA2/WPA-WPA2.");
  }

  if (apCount > 0 && millis() - lastClientDumpMs >= 20000) {
    lastClientDumpMs = millis();
    dumpConnectedClients();
  }
}
