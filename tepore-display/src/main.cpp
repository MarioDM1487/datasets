/*
  Tepore Display — M5Stack Core2
  --------------------------------
  Schermetto da stalla: legge in Bluetooth i sensori HolyIoT (gli stessi
  dell'app Tepore), mostra la temperatura del sensore INTERNO (sotto coperta) e
  ESTERNO, calcola il Δ e lo stato di comfort del cavallo. Nessun telefono
  necessario: funziona da solo, sempre acceso.

  Decodifica IDENTICA all'app (tepore.html):
    - manufacturer id 0xffff; si salta l'iBeacon (02 15 ...)
    - 7 byte  -> temp = int16 BE /10 ; hum = int16 BE /10
    - 5 byte  -> press = (b1<<16|b2<<8|b3)/100
    - MAC dal service data 0x180A, byte 1..6

  Assegnazione sensori: si tocca il pulsante IN / EX sulla riga del sensore.
  La scelta è salvata in memoria (NVS) e resta dopo lo spegnimento.

  Solo display locale per ora. L'invio online (WiFi) arriverà come secondo step
  riusando lo stesso "contratto dati" del gateway Python.
*/

#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>

// ---------- soglie comfort (modello Δ interno-esterno, profilo cavallo) ----------
// Allineate all'app: ideale 5-10°C, sudore oltre 13° o oltre 10° con umidità alta.
static const float D_FREDDO = 2, D_FRESCO = 5, D_IDEALE = 10, D_CALDO = 13, HUM_SWEAT = 80;

// ---------- palette (RGB565 calcolati a runtime) ----------
static uint16_t COL_BG, COL_CARD, COL_LINE, COL_TXT, COL_MUT;
static uint16_t COL_COLD, COL_IDEAL, COL_WARN, COL_HOT, COL_ACCENT, COL_GOLD;

// ---------- store sensori ----------
struct Sensor {
  char     id[18];     // indirizzo BLE (identità stabile della riga)
  char     mac[18];    // MAC dal service 0x180A (preferito a display)
  float    temp;       // °C
  float    hum;        // %  (NaN se assente)
  int      rssi;
  uint32_t seen;       // millis() ultimo pacchetto
  bool     used;
};
static const int MAXS = 12;
static Sensor g_sens[MAXS];
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

// ruoli assegnati (id del sensore)
static String g_roleIn, g_roleEx;
static Preferences g_prefs;

// vista: false = lista sensori, true = pannello comfort
static bool g_viewComfort = false;

// ---------- util ----------
static int findSensor(const char* id) {
  for (int i = 0; i < MAXS; i++) if (g_sens[i].used && strcmp(g_sens[i].id, id) == 0) return i;
  return -1;
}
static int slotFor(const char* id) {
  int i = findSensor(id);
  if (i >= 0) return i;
  for (int j = 0; j < MAXS; j++) if (!g_sens[j].used) return j;        // slot libero
  // altrimenti sostituisci il più vecchio
  int oldest = 0; uint32_t t = 0xFFFFFFFF;
  for (int j = 0; j < MAXS; j++) if (g_sens[j].seen < t) { t = g_sens[j].seen; oldest = j; }
  return oldest;
}

// ---------- callback scansione BLE ----------
class ScanCB : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* dev) override {
    float temp = NAN, hum = NAN; bool haveSensor = false;
    char mac[18] = {0};

    // manufacturer data (include i 2 byte company id, little-endian)
    if (dev->haveManufacturerData()) {
      std::string md = dev->getManufacturerData();
      const uint8_t* b = (const uint8_t*)md.data();
      size_t n = md.size();
      if (n >= 2) {
        uint16_t cid = (uint16_t)b[0] | ((uint16_t)b[1] << 8);
        const uint8_t* p = b + 2; size_t pn = n - 2;             // payload dopo company id
        if (cid == 0xffff) {
          bool ibeacon = (pn >= 23 && p[0] == 0x02 && p[1] == 0x15);
          if (!ibeacon && pn == 7) {
            temp = (int16_t)((p[1] << 8) | p[2]) / 10.0f;         // BE offset 1
            hum  = (int16_t)((p[3] << 8) | p[4]) / 10.0f;         // BE offset 3
            haveSensor = true;
          }
          // pn == 5 -> pressione: non mostrata su questo schermo
        }
      }
    }

    // service data 0x180A -> MAC (byte 1..6)
    for (int i = 0; i < dev->getServiceDataCount(); i++) {
      if (dev->getServiceDataUUID(i) == NimBLEUUID((uint16_t)0x180A)) {
        std::string sd = dev->getServiceData(i);
        const uint8_t* s = (const uint8_t*)sd.data();
        if (sd.size() >= 7) {
          snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                   s[1], s[2], s[3], s[4], s[5], s[6]);
        }
      }
    }

    if (!haveSensor && mac[0] == 0) return;   // pacchetto non Tepore: ignora

    char id[18];
    strncpy(id, dev->getAddress().toString().c_str(), sizeof(id) - 1);
    id[sizeof(id) - 1] = 0;

    portENTER_CRITICAL(&g_mux);
    int k = slotFor(id);
    Sensor& e = g_sens[k];
    if (!e.used || strcmp(e.id, id) != 0) {   // nuovo slot
      memset(&e, 0, sizeof(e));
      strncpy(e.id, id, sizeof(e.id) - 1);
      e.temp = NAN; e.hum = NAN;
    }
    e.used = true;
    if (mac[0]) strncpy(e.mac, mac, sizeof(e.mac) - 1);
    if (haveSensor) { e.temp = temp; e.hum = hum; }
    e.rssi = dev->getRSSI();
    e.seen = millis();
    portEXIT_CRITICAL(&g_mux);
  }
};

// ---------- comfort ----------
struct Comfort { const char* label; uint16_t color; float delta; int pos; }; // pos 0..100
static bool computeComfort(float inT, float inH, float exT, Comfort& out) {
  if (isnan(inT) || isnan(exT)) return false;
  float d = inT - exT;
  const char* key;
  if (d > D_CALDO || (d > D_IDEALE && !isnan(inH) && inH >= HUM_SWEAT)) key = "sudore";
  else if (d > D_IDEALE) key = "caldo";
  else if (d >= D_FRESCO) key = "ideale";
  else if (d >= D_FREDDO) key = "fresco";
  else key = "freddo";
  out.delta = d;
  if      (!strcmp(key, "freddo")) { out.label = "Troppo freddo"; out.color = COL_COLD; }
  else if (!strcmp(key, "fresco")) { out.label = "Fresco";        out.color = COL_COLD; }
  else if (!strcmp(key, "ideale")) { out.label = "Al caldo";      out.color = COL_IDEAL; }
  else if (!strcmp(key, "caldo"))  { out.label = "Si scalda";     out.color = COL_WARN; }
  else                             { out.label = "Sudorazione";   out.color = COL_HOT; }
  int pos = (int)(d / 16.0f * 100.0f);
  if (!strcmp(key, "sudore") && d <= D_CALDO) pos = 90;
  if (pos < 3) pos = 3; if (pos > 97) pos = 97;
  out.pos = pos;
  return true;
}

// ---------- disegno ----------
static M5Canvas canvas(&M5.Display);

// hitbox dei pulsanti IN/EX in lista (ricalcolate a ogni render)
struct Hit { int x, y, w, h; int sensorIdx; char role; };  // role 'I' o 'E'
static Hit g_hits[MAXS * 2];
static int g_nHits = 0;
// pulsanti fissi in basso
static Hit g_btnToggle = {0,0,0,0,-1,'T'};
static Hit g_btnReset  = {0,0,0,0,-1,'R'};

static void drawHeader() {
  canvas.setTextDatum(TL_DATUM);
  canvas.setTextColor(COL_TXT);
  canvas.setFont(&fonts::FreeSerifBold12pt7b);
  canvas.setTextSize(1);
  canvas.drawString("TEPORE", 12, 10);
  canvas.setFont(&fonts::Font0);
  canvas.setTextColor(COL_MUT);
  canvas.drawString("stalla", 110, 16);
  // indicatore scansione
  canvas.fillCircle(300, 18, 5, COL_IDEAL);
}

static Sensor snapshot(int i) {               // copia protetta di uno slot
  Sensor s; portENTER_CRITICAL(&g_mux); s = g_sens[i]; portEXIT_CRITICAL(&g_mux); return s;
}

static void renderComfort() {
  int iIn = g_roleIn.length() ? findSensor(g_roleIn.c_str()) : -1;
  int iEx = g_roleEx.length() ? findSensor(g_roleEx.c_str()) : -1;
  Sensor sIn = iIn >= 0 ? snapshot(iIn) : Sensor{};
  Sensor sEx = iEx >= 0 ? snapshot(iEx) : Sensor{};
  float inT = iIn >= 0 ? sIn.temp : NAN, inH = iIn >= 0 ? sIn.hum : NAN;
  float exT = iEx >= 0 ? sEx.temp : NAN;

  Comfort c;
  bool ok = computeComfort(inT, inH, exT, c);

  // pannello stato
  canvas.fillRoundRect(10, 40, 300, 92, 12, COL_CARD);
  if (ok) {
    canvas.fillCircle(30, 62, 9, c.color);
    canvas.setFont(&fonts::FreeSerifBold12pt7b);
    canvas.setTextColor(COL_TXT);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(c.label, 48, 52);
    // barra freddo-ideale-sudore
    int bx = 24, by = 92, bw = 272, bh = 12;
    canvas.fillRoundRect(bx, by, bw, bh, 6, COL_LINE);
    uint16_t seg = bw / 3;
    canvas.fillRoundRect(bx, by, seg, bh, 6, COL_COLD);
    canvas.fillRect(bx + seg, by, seg, bh, COL_IDEAL);
    canvas.fillRoundRect(bx + 2 * seg, by, seg, bh, 6, COL_HOT);
    int mx = bx + (int)(c.pos / 100.0f * bw);
    canvas.fillRect(mx - 2, by - 3, 4, bh + 6, COL_TXT);
    canvas.setFont(&fonts::Font0); canvas.setTextColor(COL_MUT);
    canvas.drawString("Freddo", bx, by + 16);
    canvas.setTextDatum(TC_DATUM); canvas.drawString("Ideale", bx + bw/2, by + 16);
    canvas.setTextDatum(TR_DATUM); canvas.drawString("Sudore", bx + bw, by + 16);
    canvas.setTextDatum(TL_DATUM);
  } else {
    canvas.setFont(&fonts::Font0); canvas.setTextColor(COL_MUT);
    canvas.setTextDatum(TL_DATUM);
    canvas.drawString(iIn < 0 ? "Assegna il sensore INTERNO (lista)" :
                      iEx < 0 ? "Assegna il sensore ESTERNO (lista)" :
                                "In attesa dei dati dai sensori...", 24, 80);
  }

  // tre riquadri: interno / esterno / delta
  const int cy = 142, ch = 62, gap = 8;
  int cw = (300 - 2 * gap) / 3;
  struct Tile { const char* k; String v; } tiles[3];
  tiles[0].k = "Interno"; tiles[0].v = iIn >= 0 && !isnan(inT) ? String(inT, 1) + "C" : "--";
  tiles[1].k = "Esterno"; tiles[1].v = iEx >= 0 && !isnan(exT) ? String(exT, 1) + "C" : "--";
  tiles[2].k = "Delta";   tiles[2].v = ok ? (String(c.delta >= 0 ? "+" : "") + String(c.delta, 1)) : "--";
  for (int t = 0; t < 3; t++) {
    int x = 10 + t * (cw + gap);
    canvas.fillRoundRect(x, cy, cw, ch, 10, COL_CARD);
    canvas.setFont(&fonts::Font0); canvas.setTextColor(COL_MUT); canvas.setTextDatum(TL_DATUM);
    canvas.drawString(tiles[t].k, x + 10, cy + 8);
    canvas.setFont(&fonts::FreeSansBold12pt7b); canvas.setTextColor(COL_TXT);
    canvas.drawString(tiles[t].v, x + 10, cy + 28);
  }
  // umidità interno
  canvas.setFont(&fonts::Font0); canvas.setTextColor(COL_MUT); canvas.setTextDatum(TL_DATUM);
  String hs = (iIn >= 0 && !isnan(inH)) ? ("Umidita pelo " + String(inH, 0) + "%") : "";
  canvas.drawString(hs, 12, 214);
}

static void renderList() {
  g_nHits = 0;
  // raccogli indici usati
  int idx[MAXS], n = 0;
  for (int i = 0; i < MAXS; i++) if (g_sens[i].used) idx[n++] = i;

  canvas.setFont(&fonts::Font0);
  canvas.setTextColor(COL_MUT); canvas.setTextDatum(TL_DATUM);
  canvas.drawString(n ? "Tocca IN (interno) o EX (esterno) per assegnare" :
                        "Nessun sensore. Accendi i sensori e avvicinali.", 12, 40);

  int y = 58; const int rh = 34;
  for (int j = 0; j < n && y < 196; j++) {
    Sensor s = snapshot(idx[j]);
    bool isIn = g_roleIn.length() && g_roleIn == s.id;
    bool isEx = g_roleEx.length() && g_roleEx == s.id;
    canvas.fillRoundRect(10, y, 300, rh - 4, 8, COL_CARD);
    // nome (MAC se noto, altrimenti indirizzo) + temp
    canvas.setFont(&fonts::Font0); canvas.setTextColor(COL_TXT); canvas.setTextDatum(TL_DATUM);
    const char* nm = s.mac[0] ? s.mac : s.id;
    canvas.drawString(nm, 16, y + 4);
    char line[48];
    if (!isnan(s.temp))
      snprintf(line, sizeof(line), "%.1fC  %s  %ddBm", s.temp,
               isnan(s.hum) ? "--" : (String(s.hum, 0) + "%").c_str(), s.rssi);
    else
      snprintf(line, sizeof(line), "-- in attesa  %ddBm", s.rssi);
    canvas.setTextColor(COL_MUT); canvas.drawString(line, 16, y + 16);
    // pulsanti IN / EX
    int bw = 40, bh = 24, bx2 = 310 - 10 - bw, bx1 = bx2 - bw - 6, by = y + 2;
    canvas.fillRoundRect(bx1, by, bw, bh, 6, isIn ? COL_ACCENT : COL_LINE);
    canvas.fillRoundRect(bx2, by, bw, bh, 6, isEx ? COL_ACCENT : COL_LINE);
    canvas.setTextColor(COL_TXT); canvas.setTextDatum(MC_DATUM);
    canvas.drawString("IN", bx1 + bw/2, by + bh/2);
    canvas.drawString("EX", bx2 + bw/2, by + bh/2);
    canvas.setTextDatum(TL_DATUM);
    g_hits[g_nHits++] = { bx1, by, bw, bh, idx[j], 'I' };
    g_hits[g_nHits++] = { bx2, by, bw, bh, idx[j], 'E' };
    y += rh;
  }
}

static void drawBottomBar() {
  // due pulsanti: cambia vista (lista/comfort) e azzera assegnazioni
  int bw = 150, bh = 30, y = 206;
  g_btnToggle = { 6, y, bw, bh, -1, 'T' };
  g_btnReset  = { 164, y, bw, bh, -1, 'R' };
  canvas.fillRoundRect(g_btnToggle.x, y, bw, bh, 8, COL_LINE);
  canvas.fillRoundRect(g_btnReset.x,  y, bw, bh, 8, COL_LINE);
  canvas.setTextColor(COL_TXT); canvas.setTextDatum(MC_DATUM); canvas.setFont(&fonts::Font0);
  canvas.drawString(g_viewComfort ? "Sensori" : "Comfort", g_btnToggle.x + bw/2, y + bh/2);
  canvas.drawString("Azzera", g_btnReset.x + bw/2, y + bh/2);
  canvas.setTextDatum(TL_DATUM);
}

static void render() {
  canvas.fillScreen(COL_BG);
  drawHeader();
  bool bothAssigned = g_roleIn.length() && g_roleEx.length();
  if (g_viewComfort && bothAssigned) renderComfort();
  else { g_viewComfort = false; renderList(); }
  drawBottomBar();
  canvas.pushSprite(0, 0);
}

// ---------- tocco ----------
static bool inside(const Hit& h, int x, int y) {
  return x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h;
}
static void saveRoles() {
  g_prefs.putString("in", g_roleIn);
  g_prefs.putString("ex", g_roleEx);
}
static void handleTouch(int x, int y) {
  if (inside(g_btnToggle, x, y)) {
    if (g_roleIn.length() && g_roleEx.length()) g_viewComfort = !g_viewComfort;
    return;
  }
  if (inside(g_btnReset, x, y)) { g_roleIn = ""; g_roleEx = ""; g_viewComfort = false; saveRoles(); return; }
  if (g_viewComfort) return;
  for (int i = 0; i < g_nHits; i++) {
    if (inside(g_hits[i], x, y)) {
      String id = g_sens[g_hits[i].sensorIdx].id;
      if (g_hits[i].role == 'I') { if (g_roleEx == id) g_roleEx = ""; g_roleIn = (g_roleIn == id) ? "" : id; }
      else                       { if (g_roleIn == id) g_roleIn = ""; g_roleEx = (g_roleEx == id) ? "" : id; }
      saveRoles();
      return;
    }
  }
}

// ---------- setup / loop ----------
static NimBLEScan* g_scan = nullptr;

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(180);
  canvas.setColorDepth(16);
  canvas.createSprite(320, 240);

  COL_BG    = M5.Display.color565(0x17, 0x12, 0x10);
  COL_CARD  = M5.Display.color565(0x26, 0x20, 0x1d);
  COL_LINE  = M5.Display.color565(0x3a, 0x33, 0x2e);
  COL_TXT   = M5.Display.color565(0xf2, 0xea, 0xe0);
  COL_MUT   = M5.Display.color565(0xa9, 0x9d, 0x90);
  COL_COLD  = M5.Display.color565(0x3f, 0x78, 0xb0);
  COL_IDEAL = M5.Display.color565(0x4f, 0x9a, 0x68);
  COL_WARN  = M5.Display.color565(0xc9, 0x8a, 0x3a);
  COL_HOT   = M5.Display.color565(0xcf, 0x5f, 0x3e);
  COL_ACCENT= M5.Display.color565(0x7c, 0x3b, 0x46);
  COL_GOLD  = M5.Display.color565(0xb9, 0x8a, 0x3e);

  g_prefs.begin("tepore", false);
  g_roleIn = g_prefs.getString("in", "");
  g_roleEx = g_prefs.getString("ex", "");
  g_viewComfort = g_roleIn.length() && g_roleEx.length();

  NimBLEDevice::init("");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  g_scan = NimBLEDevice::getScan();
  g_scan->setAdvertisedDeviceCallbacks(new ScanCB(), /*wantDuplicates*/ true);
  g_scan->setActiveScan(true);     // serve per ricevere la scan-response (service 0x180A)
  g_scan->setInterval(100);
  g_scan->setWindow(99);

  render();
}

void loop() {
  // scansione breve non bloccante-ish: 1s, poi aggiorna schermo e tocco
  g_scan->start(1, false);
  g_scan->clearResults();

  M5.update();
  auto t = M5.Touch.getDetail();
  if (t.wasPressed()) handleTouch(t.x, t.y);

  // scade i sensori non più visti da oltre 30s
  uint32_t now = millis();
  portENTER_CRITICAL(&g_mux);
  for (int i = 0; i < MAXS; i++) if (g_sens[i].used && now - g_sens[i].seen > 30000) g_sens[i].used = false;
  portEXIT_CRITICAL(&g_mux);

  render();
}
