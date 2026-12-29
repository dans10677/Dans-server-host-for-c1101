#include <Arduino.h>
#include <LovyanGFX.hpp>
#include <RotaryEncoder.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <SD.h>
#include <SPI.h>
#include <esp_task_wdt.h>
#include <vector>
#include <map>

#define PIN_POWER_ON  15 
#define FW_VERSION "v1.1.0" 
#define BTN_SIDE 6
#define PIN_ENC_A     4
#define PIN_ENC_B     5
#define PIN_ENC_BTN   0
#define SD_CS         13
#define MAX_WS_PAYLOAD 65536

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;
  lgfx::Bus_SPI      _bus;
  lgfx::Light_PWM    _light;
public:
  LGFX(void) {
    {
      auto cfg = _bus.config();
      cfg.spi_host = SPI2_HOST;
      cfg.spi_mode = 0;
      cfg.freq_write = 40000000;
      cfg.pin_sclk = 11;
      cfg.pin_mosi = 9;
      cfg.pin_miso = 10;
      cfg.pin_dc   = 16;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs       = 41;
      cfg.pin_rst      = 40;
      cfg.panel_width  = 170;
      cfg.panel_height = 320;
      cfg.offset_x     = 35;
      cfg.invert       = true;
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl      = 21;
      cfg.freq        = 44100;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    setPanel(&_panel);
  }
};

LGFX display;
RotaryEncoder encoder(PIN_ENC_A, PIN_ENC_B, RotaryEncoder::LatchMode::TWO03);
DNSServer dnsServer;
WiFiUDP stunUdp;
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");
AsyncWebSocket relay("/relay");

std::vector<String> fileList;
std::map<String, String> cloudVars;
std::map<uint32_t, String> wsFragBuf;
std::map<uint32_t, std::vector<uint8_t>> relayFragBuf;

std::map<String, uint32_t> relayRooms;
std::map<uint32_t, String> relayClientRoom;
String activeRelayCode = "";
String lastRelayHex = "";

int selectedIdx = 0;
bool selectingHotspot = false;
bool privateHotspot = false;
bool isHosting = false;
String hostedFile = "";
String hostedName = "";
String saveFilePath = "";
int lastPlayerCount = -1;
String lastRelayDisplay = "";
String lastHexDisplay = "";
bool saveDirty = false;
unsigned long lastSaveTime = 0;

String fitLabel(const String &s, size_t maxLen) {
  if (s.length() <= maxLen) return s;
  return s.substring(0, maxLen - 3) + "...";
}

String makeRoomCode() {
  const char chars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  String code = "";
  for (int i = 0; i < 5; i++) code += chars[esp_random() % (sizeof(chars) - 1)];
  return code;
}

void processStun() {
  int pktLen = stunUdp.parsePacket();
  if (pktLen < 20) return;
  uint8_t req[64];
  int r = stunUdp.read(req, min(pktLen, 64));
  if (r < 20 || req[0] != 0x00 || req[1] != 0x01) return;

  IPAddress rip = stunUdp.remoteIP();
  uint16_t rport = stunUdp.remotePort();

  uint8_t resp[32];
  resp[0] = 0x01; resp[1] = 0x01; // Binding Success Response
  resp[2] = 0x00; resp[3] = 0x0C; // Message Length: 12 bytes
  memcpy(resp + 4, req + 4, 16);  // Magic Cookie + 12-byte Transaction ID

  // XOR-MAPPED-ADDRESS Attribute (0x0020, length 8)
  resp[20] = 0x00; resp[21] = 0x20;
  resp[22] = 0x00; resp[23] = 0x08;
  resp[24] = 0x00;
  resp[25] = 0x01; // IPv4
  uint16_t xPort = rport ^ 0x2112;
  resp[26] = (xPort >> 8) & 0xFF;
  resp[27] = xPort & 0xFF;
  resp[28] = rip[0] ^ 0x21;
  resp[29] = rip[1] ^ 0x12;
  resp[30] = rip[2] ^ 0xA4;
  resp[31] = rip[3] ^ 0x42;

  stunUdp.beginPacket(rip, rport);
  stunUdp.write(resp, 32);
  stunUdp.endPacket();
}

void loadWorldSave() {
  cloudVars.clear();
  if (!SD.exists("/saves")) SD.mkdir("/saves");
  if (!SD.exists(saveFilePath)) return;
  File f = SD.open(saveFilePath, FILE_READ);
  if (!f) return;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    int sep = line.indexOf('=');
    if (sep > 0) cloudVars[line.substring(0, sep)] = line.substring(sep + 1);
  }
  f.close();
}

void writeWorldSave() {
  if (!saveDirty || cloudVars.empty()) return;
  if (!SD.exists("/saves")) SD.mkdir("/saves");
  File f = SD.open(saveFilePath, FILE_WRITE);
  if (!f) return;
  for (auto const &kv : cloudVars) {
    f.print(kv.first);
    f.print("=");
    f.println(kv.second);
  }
  f.close();
  saveDirty = false;
  lastSaveTime = millis();
}

void drawMenu() {
  display.fillScreen(TFT_BLACK);
  display.setTextWrap(false);
  display.setTextSize(2);
  display.setTextColor(TFT_CYAN, TFT_BLACK);
  display.setCursor(10, 10);
  display.println("DANS SERVER HOST");
  display.drawFastHLine(0, 34, 320, TFT_DARKGREY);

  if (fileList.empty()) {
    display.setTextColor(TFT_RED, TFT_BLACK);
    display.setCursor(10, 60);
    display.println("No files in /games");
    display.setTextSize(1);
    display.setCursor(10, 90);
    display.println("Add .html or .html.gz to SD:/games");
    return;
  }

  int startIdx = (selectedIdx / 5) * 5;
  for (int i = startIdx; i < (int)fileList.size() && i < startIdx + 5; i++) {
    int y = 45 + ((i - startIdx) * 24);
    if (i == selectedIdx) {
      display.fillRect(5, y - 2, 310, 22, TFT_BLUE);
      display.setTextColor(TFT_WHITE, TFT_BLUE);
    } else {
      display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    }
    display.setCursor(12, y);
    display.println(fitLabel(fileList[i], 23));
  }
}

void drawHotspotPrompt() {
  display.fillScreen(TFT_BLACK);
  display.setTextWrap(false);
  display.setTextSize(2);
  display.setTextColor(TFT_CYAN, TFT_BLACK);
  display.setCursor(10, 10);
  display.println("HOTSPOT TYPE");
  display.drawFastHLine(0, 34, 320, TFT_DARKGREY);

  display.setTextSize(1);
  display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  display.setCursor(10, 44);
  display.println(fitLabel(fileList[selectedIdx], 48));

  display.setTextSize(2);
  if (!privateHotspot) {
    display.fillRect(10, 66, 300, 30, TFT_BLUE);
    display.setTextColor(TFT_WHITE, TFT_BLUE);
  } else {
    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  }
  display.setCursor(18, 73);
  display.println("Open (No Password)");

  if (privateHotspot) {
    display.fillRect(10, 104, 300, 30, TFT_BLUE);
    display.setTextColor(TFT_WHITE, TFT_BLUE);
  } else {
    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  }
  display.setCursor(18, 111);
  display.println("Private (12345678)");

  display.setTextSize(1);
  display.setTextColor(TFT_YELLOW, TFT_BLACK);
  display.setCursor(10, 146);
  display.println("Click to launch | Hold 1s to go back");
}

void drawHostingScreen() {
  int players = ws.count() + relayClientRoom.size();
  lastPlayerCount = players;
  lastRelayDisplay = activeRelayCode;
  lastHexDisplay = lastRelayHex;
  String lowerName = hostedName;
  lowerName.toLowerCase();
  bool isEagler = (lowerName.indexOf("eagler") != -1 || lowerName.indexOf("eagy") != -1);
  bool isMultiplayer = (players > 1);

  display.fillScreen(TFT_BLACK);
  display.setTextWrap(false);
  display.setTextSize(2);
  display.setTextColor(isMultiplayer ? TFT_MAGENTA : TFT_GREEN, TFT_BLACK);
  display.setCursor(10, 10);
  display.println(isMultiplayer ? "LAN MULTIPLAYER" : "HOSTING LIVE");
  display.drawFastHLine(0, 34, 320, TFT_DARKGREY);

  display.setTextSize(1);
  display.setTextColor(TFT_WHITE, TFT_BLACK);
  display.setCursor(10, 44);
  display.print("File: ");
  display.println(fitLabel(hostedName, 42));

  display.setCursor(10, 62);
  if (privateHotspot) {
    display.println("Wi-Fi: DansServer-VIP (Pass: 12345678)");
  } else {
    display.println("Wi-Fi: DansServer-AP (Open)");
  }

  display.setCursor(10, 80);
  display.print("URL: http://");
  display.println(WiFi.softAPIP());

  if (activeRelayCode.length() > 0) {
    display.setTextColor(TFT_GREEN, TFT_BLACK);
    display.setCursor(10, 98);
    display.printf("Room: %s (%d peers)\n", activeRelayCode.c_str(), (int)relayClientRoom.size());
  } else if (isEagler) {
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.setCursor(10, 98);
    display.println("Relay: ws://192.168.4.1/relay");
  } else if (isMultiplayer) {
    display.setTextColor(TFT_CYAN, TFT_BLACK);
    display.setCursor(10, 98);
    display.printf("Players Online: %d | Saved Vars: %d\n", players, (int)cloudVars.size());
  }

  if (lastRelayHex.length() > 0) {
    display.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    display.setCursor(10, 116);
    display.print("Hex: ");
    display.println(fitLabel(lastRelayHex, 42));
  }

  display.setTextColor(TFT_YELLOW, TFT_BLACK);
  display.setCursor(10, 138);
  display.println("Hold wheel 1s to save & exit");
}
String readASCII8(const uint8_t *data, size_t len, size_t &pos) {
  if (pos >= len) return "";
  uint8_t sLen = data[pos++];
  String out = "";
  for (size_t i = 0; i < sLen && pos < len; i++) out += (char)data[pos++];
  return out;
}

void appendASCII8(std::vector<uint8_t> &buf, const String &s) {
  uint8_t sLen = (uint8_t)min((size_t)255, s.length());
  buf.push_back(sLen);
  for (size_t i = 0; i < sLen; i++) buf.push_back((uint8_t)s[i]);
}

void sendICEServers(AsyncWebSocketClient *client) {
  uint8_t ice[3] = {0x01, 0x00, 0x00};
  client->binary(ice, 3);
}






String clientPeerId(uint32_t cid) {
  char buf[16];
  snprintf(buf, sizeof(buf), "P%04u", (unsigned)(cid % 10000));
  return String(buf);
}
String rewriteMdnsJson(const String &json, const String &senderIp) {
  String out = json;
  int idx = 0;
  while ((idx = out.indexOf(".local", idx)) != -1) {
    int start = idx - 36;
    if (start >= 0 && out.charAt(start + 8) == '-' && out.charAt(start + 13) == '-' &&
        out.charAt(start + 18) == '-' && out.charAt(start + 23) == '-') {
      out = out.substring(0, start) + senderIp + out.substring(idx + 6);
      idx = start + senderIp.length();
    } else {
      idx += 6;
    }
  }
  return out;
}


void onRelayEvent(AsyncWebSocket *srv, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len) {
  uint32_t cid = client->id();
  if (type == WS_EVT_DISCONNECT) {
    relayFragBuf.erase(cid);
    if (relayClientRoom.count(cid)) {
      String code = relayClientRoom[cid];
      relayClientRoom.erase(cid);
      if (relayRooms.count(code) && relayRooms[code] == cid) {
        relayRooms.erase(code);
        if (activeRelayCode == code) activeRelayCode = "";
      }
      String pid = clientPeerId(cid);
      std::vector<uint8_t> disc = {0xFE};
      appendASCII8(disc, pid);
      for (auto const &kv : relayClientRoom) {
        if (kv.second == code) {
          AsyncWebSocketClient *peer = srv->client(kv.first);
          if (peer && peer->status() == WS_CONNECTED && peer->canSend()) peer->binary(disc.data(), disc.size());
        }
      }
    }
    return;
  }

  if (type != WS_EVT_DATA || len == 0) return;
  AwsFrameInfo *info = (AwsFrameInfo*)arg;
  if (info->len > 16384) {
    relayFragBuf.erase(cid);
    return;
  }

  if (info->index == 0) {
    relayFragBuf[cid].clear();
    relayFragBuf[cid].reserve(info->len);
  }
  std::vector<uint8_t> &pkt = relayFragBuf[cid];
  pkt.insert(pkt.end(), data, data + len);

  if (!info->final || (info->index + len) < info->len) return;

  const uint8_t *fullData = pkt.data();
  size_t fullLen = pkt.size();

     if (fullData[0] == 0x03 || fullData[0] == 0x04) {
    char hexDbg[64] = {0};
    for (size_t i = 0; i < min(fullLen, (size_t)12); i++) {
      snprintf(hexDbg + strlen(hexDbg), sizeof(hexDbg) - strlen(hexDbg), "%02X ", fullData[i]);
    }
    lastRelayHex = String(hexDbg);
  }


  uint8_t pktId = fullData[0];
  size_t pos = 1;

  if (pktId == 0x00 && fullLen >= 3) {
    uint8_t connType = fullData[pos++];
    uint8_t connVer  = fullData[pos++];
    (void)connVer;
    String reqCode = readASCII8(fullData, fullLen, pos);

    if (connType == 3) {
      std::vector<uint8_t> pong = {0x69, 0x01};
      appendASCII8(pong, "DansServerHost Relay");
      appendASCII8(pong, "DansServerHost");
      client->binary(pong.data(), pong.size());
    } else if (connType == 1) {
      String code = makeRoomCode();
      relayRooms[code] = cid;
      relayClientRoom[cid] = code;
      activeRelayCode = code;

      std::vector<uint8_t> assign = {0x00, 0x01, 0x01};
      appendASCII8(assign, code); 
      client->binary(assign.data(), assign.size());

      sendICEServers(client);
    } else if (connType == 2) {
      reqCode.toUpperCase();
      if (relayRooms.count(reqCode)) {
        uint32_t hostId = relayRooms[reqCode];
        AsyncWebSocketClient *host = srv->client(hostId);
        if (host && host->status() == WS_CONNECTED) {
          relayClientRoom[cid] = reqCode;
          String guestId = clientPeerId(cid);

          std::vector<uint8_t> hsGuest = {0x00, 0x02, 0x01};
          appendASCII8(hsGuest, guestId);
          client->binary(hsGuest.data(), hsGuest.size());

          sendICEServers(client);

          std::vector<uint8_t> newCli = {0x02};
          appendASCII8(newCli, guestId);
          host->binary(newCli.data(), newCli.size());
        }
      } else {
        std::vector<uint8_t> fail = {0x06};
        appendASCII8(fail, "Invalid room code");
        client->binary(fail.data(), fail.size());
      }
    }
  } else if (pktId == 0x06 && relayClientRoom.count(cid)) {
  String targetPeer = readASCII8(fullData, fullLen, pos);
  String code = relayClientRoom[cid];
  for (auto const &kv : relayClientRoom) {
    if (kv.second == code && clientPeerId(kv.first) == targetPeer) {
      AsyncWebSocketClient *badGuest = srv->client(kv.first);
      if (badGuest) badGuest->close();
      break;
    }
  }
      } else if (pktId == 0x10 && relayClientRoom.count(cid)) {
    String code = relayClientRoom[cid];
    uint32_t hostId = relayRooms.count(code) ? relayRooms[code] : 0;

    if (cid != hostId) {
      // Guest -> Host: prepend senderPeerId so Host knows which guest sent it
      AsyncWebSocketClient *host = srv->client(hostId);
      if (host && host->status() == WS_CONNECTED && host->canSend()) {
        String senderPeer = clientPeerId(cid);
        std::vector<uint8_t> fwd = {0x10};
        appendASCII8(fwd, senderPeer);
        fwd.insert(fwd.end(), fullData + 1, fullData + fullLen);
        host->binary(fwd.data(), fwd.size());
      }
    } else {
      // Host -> Specific Guest: read targetPeerId and send payload only to that guest
      String targetPeer = readASCII8(fullData, fullLen, pos);
      for (auto const &kv : relayClientRoom) {
        if (kv.first != cid && kv.second == code && clientPeerId(kv.first) == targetPeer) {
          AsyncWebSocketClient *peer = srv->client(kv.first);
          if (peer && peer->status() == WS_CONNECTED && peer->canSend()) {
            std::vector<uint8_t> fwd = {0x10};
            fwd.insert(fwd.end(), fullData + pos, fullData + fullLen);
            peer->binary(fwd.data(), fwd.size());
          }
          break;
        }
      }
    }

  } else if ((pktId == 0x03 || pktId == 0x04) && relayClientRoom.count(cid)) {
    String targetPeer = readASCII8(fullData, fullLen, pos);
    String code = relayClientRoom[cid];
    String senderPeer = clientPeerId(cid);

    std::vector<uint8_t> fwd = {pktId};
    appendASCII8(fwd, senderPeer);

    if ((pktId == 0x03 || pktId == 0x04) && pos + 2 <= fullLen) {
      uint16_t jLen = ((uint16_t)fullData[pos] << 8) | fullData[pos + 1];
      pos += 2;
      String rawJson = "";
      for (uint16_t i = 0; i < jLen && pos < fullLen; i++) rawJson += (char)fullData[pos++];
      String fixedJson = rewriteMdnsJson(rawJson, client->remoteIP().toString());
      uint16_t newLen = (uint16_t)fixedJson.length();
      fwd.push_back((uint8_t)(newLen >> 8));
      fwd.push_back((uint8_t)(newLen & 0xFF));
      for (uint16_t i = 0; i < newLen; i++) fwd.push_back((uint8_t)fixedJson[i]);
    } else {
      while (pos < fullLen) fwd.push_back(fullData[pos++]);
    }

    for (auto const &kv : relayClientRoom) {
      if (kv.first != cid && kv.second == code) {
        if (targetPeer.length() == 0 || clientPeerId(kv.first) == targetPeer || kv.first == relayRooms[code]) {
          AsyncWebSocketClient *peer = srv->client(kv.first);
          if (peer && peer->status() == WS_CONNECTED && peer->canSend()) peer->binary(fwd.data(), fwd.size());
        }
      }
    }
  }

  relayFragBuf.erase(cid);
}

void onWsEvent(AsyncWebSocket *srv, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len) {
  if (type == WS_EVT_DISCONNECT) {
    wsFragBuf.erase(client->id());
    return;
  }
  if (type != WS_EVT_DATA) return;
  AwsFrameInfo *info = (AwsFrameInfo*)arg;
  if (info->opcode != WS_TEXT) return;
  if (info->len > MAX_WS_PAYLOAD) {
    wsFragBuf.erase(client->id());
    return;
  }

  if (info->index == 0) {
    wsFragBuf[client->id()] = "";
    wsFragBuf[client->id()].reserve(info->len + 2);
  }
  String &msg = wsFragBuf[client->id()];
  for (size_t i = 0; i < len; i++) msg += (char)data[i];

  if (!info->final || (info->index + len) < info->len) return;

  int start = 0;
  while (start < (int)msg.length()) {
    int nl = msg.indexOf('\n', start);
    String line = (nl == -1) ? msg.substring(start) : msg.substring(start, nl);
    start = (nl == -1) ? msg.length() : nl + 1;
    line.trim();
    if (line.length() == 0) continue;

    if (line.indexOf("\"handshake\"") != -1) {
      for (auto const &kv : cloudVars) {
        String initMsg = "{\"method\":\"set\",\"name\":\"" + kv.first + "\",\"value\":" + kv.second + "}\n";
        client->text(initMsg);
      }
    } else {
      int namePos = line.indexOf("\"name\":\"");
      int valPos = line.indexOf("\"value\":");
      if (line.indexOf("\"set\"") != -1 && namePos != -1 && valPos != -1) {
        int nStart = namePos + 8;
        int nEnd = line.indexOf("\"", nStart);
        if (nEnd != -1) {
          String varName = line.substring(nStart, nEnd);
          String rawVal = line.substring(valPos + 8);
          rawVal.trim();
          if (rawVal.endsWith("}")) rawVal.remove(rawVal.length() - 1);
          rawVal.trim();
          cloudVars[varName] = rawVal;
          saveDirty = true;
        }
      }
      String out = line + "\n";
      for (auto &c : srv->getClients()) {
        if (c.id() != client->id() && c.status() == WS_CONNECTED && c.canSend()) {
          c.text(out);
        }
      }
    }
  }
  wsFragBuf.erase(client->id());
}

void scanGamesFolder() {
  fileList.clear();
  if (!SD.exists("/games")) SD.mkdir("/games");
  File root = SD.open("/games");
  File file = root.openNextFile();
  while (file) {
    if (!file.isDirectory()) {
      String name = String(file.name());
      if (name.endsWith(".html") || name.endsWith(".gz")) fileList.push_back(name);
    }
    file = root.openNextFile();
  }
}

String getPortalHTML() {
  String ip = WiFi.softAPIP().toString();
  String html = "<!DOCTYPE html><html><head><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
  html += "<title>Dans Server Host</title>";
  html += "<style>body{background:#111;color:#fff;font-family:sans-serif;text-align:center;padding:40px 20px}";
  html += ".card{background:#1e1e2e;border-radius:14px;padding:30px;max-width:400px;margin:auto;box-shadow:0 8px 24px rgba(0,0,0,.5)}";
  html += "a{display:inline-block;margin-top:20px;padding:14px 28px;background:#00b4d8;color:#000;font-weight:bold;text-decoration:none;border-radius:8px;font-size:18px}</style></head>";
  html += "<body><div class=\"card\"><h2>Dan's Server Offline Host</h2>";
  html += "<p>Ready to stream: <b>" + hostedName + "</b></p>";
  html += "<a href=\"http://" + ip + "/game/" + hostedName + "\">Launch Game</a>";
  html += "<p style=\"font-size:12px;color:#888;margin-top:20px\">Cloud WS: ws://" + ip + "/ws | Eagler Relay: ws://" + ip + "/relay</p>";
  html += "</div></body></html>";
  return html;
}

void startHosting(String filename) {
  hostedName = filename;
  hostedFile = "/games/" + filename;
  saveFilePath = "/saves/" + filename + ".sav"; 

  loadWorldSave();
  relayRooms.clear();
  relayClientRoom.clear();
  activeRelayCode = "";
  lastRelayHex = "";

  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  if (privateHotspot) {
    WiFi.softAP("DansServer-VIP", "12345678");
  } else {
    WiFi.softAP("DansServer-AP");
  }
  WiFi.setTxPower(WIFI_POWER_19_5dBm);
  dnsServer.start(53, "*", WiFi.softAPIP());
  stunUdp.begin(3478);

  String portalUrl = "http://" + WiFi.softAPIP().toString() + "/";
  String gameRoute = "/game/" + filename;

  server.reset();
  ws.onEvent(onWsEvent);
  relay.onEvent(onRelayEvent);
  server.addHandler(&ws);
  server.addHandler(&relay);
server.on(gameRoute.c_str(), HTTP_GET, [](AsyncWebServerRequest *request) {
  File f = SD.open(hostedFile, FILE_READ);
  if (!f) {
    request->send(404, "text/plain", "Game file not found");
    return;
  }
  AsyncWebServerResponse *response = request->beginResponse(f, hostedFile, "text/html");
  if (hostedFile.endsWith(".gz")) {
    response->addHeader("Content-Encoding", "gzip");
  }
  response->addHeader("Cache-Control", "public, max-age=86400");
  request->send(response);
});


server.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
request->send(200, "text/html", getPortalHTML());
});
  String captiveHTML = "<!DOCTYPE html><html><head><meta http-equiv=\"refresh\" content=\"0;url=" + portalUrl + "\"></head><body><a href=\"" + portalUrl + "\">Open Dans Server Host</a></body></html>";
server.on("/generate_204", HTTP_GET, [portalUrl](AsyncWebServerRequest *request) { request->redirect(portalUrl); });
server.on("/hotspot-detect.html", HTTP_GET, [captiveHTML](AsyncWebServerRequest *request) { request->send(200, "text/html", captiveHTML); });
server.on("/connecttest.txt", HTTP_GET, [captiveHTML](AsyncWebServerRequest *request) { request->send(200, "text/html", captiveHTML); });
server.on("/ncsi.txt", HTTP_GET, [captiveHTML](AsyncWebServerRequest *request) { request->send(200, "text/html", captiveHTML); });
server.on("/redirect", HTTP_GET, [captiveHTML](AsyncWebServerRequest *request) { request->send(200, "text/html", captiveHTML); });
server.onNotFound([captiveHTML](AsyncWebServerRequest *request) { request->send(200, "text/html", captiveHTML); });
server.begin();
isHosting = true;
drawHostingScreen();
} 
bool screenAsleep = false;
unsigned long sideHoldStart = 0;

void setupButtons() {
  pinMode(BTN_SIDE, INPUT_PULLUP);
}

void handleButtons() {
  if (digitalRead(BTN_SIDE) == LOW) {
    if (sideHoldStart == 0) sideHoldStart = millis();
    if (millis() - sideHoldStart > 2000) {
      display.setBrightness(0);
      esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
      esp_deep_sleep_start();
    }
  } else if (sideHoldStart != 0) {
    if (millis() - sideHoldStart < 2000) {
      screenAsleep = !screenAsleep;
      display.setBrightness(screenAsleep ? 0 : 255);
    }
    sideHoldStart = 0;
  }
}

void setup() { 
setupButtons();
esp_task_wdt_deinit();
pinMode(PIN_POWER_ON, OUTPUT);
digitalWrite(PIN_POWER_ON, HIGH);
delay(150);
pinMode(PIN_ENC_BTN, INPUT_PULLUP);
Serial.begin(115200);
display.init();
display.setBrightness(255);
display.setRotation(3);
if (!SD.begin(SD_CS, SPI, 40000000)) {
display.fillScreen(TFT_BLACK);
display.setTextColor(TFT_RED);
display.setTextSize(2);
display.setCursor(10, 60);
display.println("SD Card Failed!");
while (true) delay(100);
}
scanGamesFolder();
drawMenu();
}
void loop() {
if (isHosting) { 
handleButtons();
dnsServer.processNextRequest();
processStun();
ws.cleanupClients();
relay.cleanupClients();
static unsigned long lastPing = 0;
if (millis() - lastPing > 2000) {
lastPing = millis();
ws.pingAll();
relay.pingAll();
}
int totalPlayers = ws.count() + relayClientRoom.size();
if (totalPlayers != lastPlayerCount || activeRelayCode != lastRelayDisplay || lastRelayHex != lastHexDisplay) {
drawHostingScreen();
}
if (saveDirty && (millis() - lastSaveTime > 60000)) {
writeWorldSave();
if (totalPlayers > 1) drawHostingScreen();
}
if (digitalRead(PIN_ENC_BTN) == LOW) {
unsigned long t = millis();
while (digitalRead(PIN_ENC_BTN) == LOW) {
if (millis() - t > 1000) {
writeWorldSave();
ESP.restart();
}
delay(10);
}
}
return;
}
encoder.tick();
int newPos = encoder.getPosition();
static int lastPos = 0;
if (selectingHotspot) {
if (newPos != lastPos) {
privateHotspot = !privateHotspot;
lastPos = newPos;
drawHotspotPrompt();
}
if (digitalRead(PIN_ENC_BTN) == LOW) {
unsigned long t = millis();
while (digitalRead(PIN_ENC_BTN) == LOW) {
if (millis() - t > 800) {
selectingHotspot = false;
drawMenu();
while (digitalRead(PIN_ENC_BTN) == LOW) delay(10);
return;
}
delay(10);
}
startHosting(fileList[selectedIdx]);
}
return;
}
if (newPos != lastPos && !fileList.empty()) {
int dir = (newPos > lastPos) ? 1 : -1;
selectedIdx = (selectedIdx + dir + fileList.size()) % fileList.size();
lastPos = newPos;
drawMenu();
}
if (digitalRead(PIN_ENC_BTN) == LOW && !fileList.empty()) {
delay(50);
if (digitalRead(PIN_ENC_BTN) == LOW) {
while (digitalRead(PIN_ENC_BTN) == LOW) delay(10);
selectingHotspot = true;
privateHotspot = false;
drawHotspotPrompt();
}
}
}