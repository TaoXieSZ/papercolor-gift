// PaperColor companion — a 3-page BLE-fed e-ink board.
//
//   Page 0  smao     a baked 6-color avatar (the default boot/"lock" screen)
//   Page 1  README   the owner's public GitHub profile README, paginated text
//   Page 2  rbx      an optional enterprise-GitHub profile README (same render)
//
// The avatar is baked into the firmware (no data needed). The two README pages
// are pushed over BLE (no WiFi) by the host daemon tools/push_pages.py, which
// owns the single BLE link and sends one message per page. Button A cycles
// pages; B pages through the visible README; C forces a color refresh. The panel
// only repaints when the visible page's content changed (e-paper refresh is slow
// + flickers), and the avatar is the one page rendered in color.
//
// Wire protocol (host -> board, RX characteristic, terminated by 0x04 EOT):
//   leading control lines, each "@KEY value\n":
//     @TIME 2026-06-25 14:30:00   set the RTC
//     @PAGE readme|rbx            route the body to a README page
//   then the page body (cleaned README markdown), then 0x04.
//
// Display/RTC/Power API is verbatim from M5Stack's PaperColor examples; BLE API
// from the NimBLE-Arduino 2.x server example.

#include <Arduino.h>
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <time.h>
#include <string>
#include <vector>
#include "smao_img.h"

#ifndef DEVICE_NAME
#define DEVICE_NAME "PaperColor-Todo"
#endif
#ifndef MAX_DOC_BYTES
#define MAX_DOC_BYTES 16384
#endif

static const char* NUS_SERVICE = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
static const char* NUS_RX      = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";
static const char* NUS_TX      = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";

static constexpr int MARGIN = 16;

// Three-page gift board. PG_SMAO is the default "lock screen": a static color
// avatar carrying no pushed data, rendered on-device from a baked image.
// PG_README = public profile README, PG_RBX = optional enterprise-GitHub README.
// Button A cycles the three; button B pages through whichever README is current.
enum Page { PG_SMAO = 0, PG_README = 1, PG_RBX = 2, PG_COUNT = 3 };
static const char* const PAGE_NAME[PG_COUNT] = {"SMAO", "README", "RBX"};

static M5Canvas canvas(&M5.Display);

static int g_page = PG_SMAO;             // boot rests on the avatar (lock screen)
static std::string g_doc[PG_COUNT];     // body per page (PG_SMAO unused)
static uint32_t g_hash[PG_COUNT] = {0, 0, 0};
static bool g_bleConnected = false;
static char g_lastUpdate[8] = "--:--";
static int g_lastRenderDay = -1;

static SemaphoreHandle_t g_lock;
static std::string g_rxAccum;               // BLE task accumulates here
static std::vector<std::string> g_queue;    // completed docs awaiting loop()
static NimBLECharacteristic* g_txChar = nullptr;

// ------------------------------------------------------------- utilities

static uint32_t fnv1a(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) { h ^= c; h *= 16777619u; }
    return h;
}

static int utf8GlyphLen(uint8_t c) {
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x6) return 2;
    if ((c >> 4) == 0xE) return 3;
    if ((c >> 3) == 0x1E) return 4;
    return 1;
}

static std::vector<String> wrapText(const String& s, int maxW) {
    std::vector<String> out;
    String cur;
    int i = 0, n = s.length();
    while (i < n) {
        int l = utf8GlyphLen((uint8_t)s[i]);
        if (i + l > n) l = n - i;
        String g = s.substring(i, i + l);
        if (cur.length() > 0 && canvas.textWidth(cur + g) > maxW) { out.push_back(cur); cur = g; }
        else cur += g;
        i += l;
    }
    if (cur.length() > 0) out.push_back(cur);
    if (out.empty()) out.push_back("");
    return out;
}

static std::vector<String> splitLines(const std::string& body) {
    std::vector<String> lines;
    int start = 0, n = body.size();
    while (start < n) {
        int nl = body.find('\n', start);
        std::string l = (nl < 0) ? body.substr(start) : body.substr(start, nl - start);
        start = (nl < 0) ? n : nl + 1;
        String s(l.c_str()); s.replace("\r", "");
        lines.push_back(s);
    }
    return lines;
}

static void setRtcFrom(const String& spec) {  // "YYYY-MM-DD HH:MM:SS"
    int Y, Mo, D, h, mi, s = 0;
    if (sscanf(spec.c_str(), "%d-%d-%d %d:%d:%d", &Y, &Mo, &D, &h, &mi, &s) < 5) return;
    struct tm t = {};
    t.tm_year = Y - 1900; t.tm_mon = Mo - 1; t.tm_mday = D;
    t.tm_hour = h; t.tm_min = mi; t.tm_sec = s;
    M5.Rtc.setDateTime(&t);
}

// ------------------------------------------------------------- shared chrome

// Cream-card palette helpers via M5GFX 16-bit color macros mapped to E6 gamut.
static uint16_t COL_INK, COL_MUTE;

static int drawHeader(const String& title) {
    const int W = M5.Display.width();
    canvas.setTextDatum(top_left);
    canvas.setFont(&fonts::efontCN_24);
    canvas.setTextColor(BLACK);
    canvas.drawString(title, MARGIN, MARGIN);

    // page dots, top-right
    int r = 4, gap = 14, x = W - MARGIN - (PG_COUNT - 1) * gap;
    int cy = MARGIN + 12;
    for (int i = 0; i < PG_COUNT; ++i) {
        if (i == g_page) canvas.fillCircle(x + i * gap, cy, r, BLUE);
        else canvas.drawCircle(x + i * gap, cy, r, COL_MUTE);
    }
    int hb = MARGIN + 36;
    canvas.drawFastHLine(MARGIN, hb, W - 2 * MARGIN, RED);
    canvas.drawFastHLine(MARGIN, hb + 1, W - 2 * MARGIN, RED);
    return hb + 14;
}

static int g_footerH = 42;
static void drawFooter(const String& left) {
    const int W = M5.Display.width(), H = M5.Display.height();
    int fy = H - g_footerH + 9;
    canvas.drawFastHLine(MARGIN, H - g_footerH, W - 2 * MARGIN, BLACK);
    canvas.setFont(&fonts::efontCN_16);

    canvas.setTextDatum(top_left);
    canvas.setTextColor(BLACK);
    canvas.drawString(left, MARGIN, fy);

    canvas.setTextDatum(top_center);
    char c[28];
    snprintf(c, sizeof(c), "%s %s", g_bleConnected ? "BLE" : "离线", g_lastUpdate);
    canvas.setTextColor(g_bleConnected ? BLUE : RED);
    canvas.drawString(c, W / 2, fy);

    int bat = M5.Power.getBatteryLevel();
    bool usb = (M5.Power.getVBUSVoltage() > 1000);
    char b[12];
    snprintf(b, sizeof(b), "%d%%%s", bat, usb ? "+" : "");
    canvas.setTextDatum(top_right);
    canvas.setTextColor(usb ? GREEN : (bat <= 20 ? RED : BLACK));
    canvas.drawString(b, W - MARGIN, fy);
}

// ------------------------------------------------------------- README page

static int g_readmePage = 0;        // which screen of the (multi-page) README
static int g_readmeNumPages = 1;

// One wrapped display row + how it should be drawn.
enum RKind { RK_BODY, RK_BULLET, RK_BULLETCONT, RK_H1, RK_H2, RK_RULE, RK_GAP };

// Render a profile README (markdown pushed by the daemon, already emoji/link/
// bold-cleaned) from doc `slot`, titled `title`, as paginated text. Button B
// advances g_readmePage (shared: only one README is visible at a time).
static void renderReadme(int slot, const char* title) {
    const int W = M5.Display.width(), H = M5.Display.height();
    int top = drawHeader(String(title));
    const int usableBottom = H - g_footerH;
    const int bulletX = MARGIN + 14;
    const int bodyMaxW = W - 2 * MARGIN, bulletMaxW = W - MARGIN - bulletX;

    struct Row { String text; uint8_t kind; int h; };
    std::vector<Row> rows;
    for (const String& raw : splitLines(g_doc[slot])) {
        String line = raw; line.trim();
        if (line.startsWith("@")) continue;
        if (line.isEmpty()) { rows.push_back({String(""), RK_GAP, 8}); continue; }
        if (line == "---" || line == "***" || line == "___") {
            rows.push_back({String(""), RK_RULE, 14}); continue;
        }
        int hashes = 0; while (hashes < (int)line.length() && line[hashes] == '#') hashes++;
        if (hashes > 0 && hashes < (int)line.length() && line[hashes] == ' ') {
            String t = line.substring(hashes + 1); t.trim();
            uint8_t kind = (hashes <= 3) ? RK_H1 : RK_H2;
            canvas.setFont(kind == RK_H1 ? &fonts::efontCN_24 : &fonts::efontCN_16);
            int lh = canvas.fontHeight();
            for (const auto& w : wrapText(t, bodyMaxW)) rows.push_back({w, kind, lh + 6});
            rows.push_back({String(""), RK_GAP, 4});
            continue;
        }
        bool bullet = false; String t = line;
        if (line.startsWith("- ") || line.startsWith("* ")) { bullet = true; t = line.substring(2); t.trim(); }
        canvas.setFont(&fonts::efontCN_16);
        int lh = canvas.fontHeight();
        auto wl = wrapText(t, bullet ? bulletMaxW : bodyMaxW);
        for (size_t i = 0; i < wl.size(); ++i) {
            uint8_t k = bullet ? (i == 0 ? RK_BULLET : RK_BULLETCONT) : RK_BODY;
            rows.push_back({wl[i], k, lh + 4});
        }
    }

    // paginate by accumulated height
    const int pageH = usableBottom - top;
    std::vector<int> pageOf(rows.size(), 0);
    int page = 0, yacc = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (yacc + rows[i].h > pageH && yacc > 0) { page++; yacc = 0; }
        pageOf[i] = page; yacc += rows[i].h;
    }
    g_readmeNumPages = page + 1;
    if (g_readmePage >= g_readmeNumPages) g_readmePage = g_readmeNumPages - 1;
    if (g_readmePage < 0) g_readmePage = 0;

    // draw the current page
    canvas.setTextDatum(top_left);
    int y = top;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (pageOf[i] != g_readmePage) continue;
        const Row& r = rows[i];
        switch (r.kind) {
            case RK_RULE:
                canvas.drawFastHLine(MARGIN, y + r.h / 2, W - 2 * MARGIN, COL_MUTE); break;
            case RK_GAP: break;
            case RK_H1:
                canvas.setFont(&fonts::efontCN_24); canvas.setTextColor(BLACK);
                canvas.drawString(r.text, MARGIN, y); break;
            case RK_H2:
                canvas.setFont(&fonts::efontCN_16); canvas.setTextColor(BLACK);
                canvas.fillRect(MARGIN, y + 2, 4, 16, BLUE);
                canvas.drawString(r.text, bulletX, y); break;
            case RK_BULLET:
                canvas.setFont(&fonts::efontCN_16); canvas.setTextColor(COL_INK);
                canvas.fillCircle(MARGIN + 4, y + canvas.fontHeight() / 2, 2, BLUE);
                canvas.drawString(r.text, bulletX, y); break;
            case RK_BULLETCONT:
                canvas.setFont(&fonts::efontCN_16); canvas.setTextColor(COL_INK);
                canvas.drawString(r.text, bulletX, y); break;
            default:  // RK_BODY
                canvas.setFont(&fonts::efontCN_16); canvas.setTextColor(BLACK);
                canvas.drawString(r.text, MARGIN, y); break;
        }
        y += r.h;
    }

    char foot[28];
    if (rows.empty())
        snprintf(foot, sizeof(foot), "等待数据…");
    else
        snprintf(foot, sizeof(foot), "%d/%d  B翻页", g_readmePage + 1, g_readmeNumPages);
    drawFooter(String(foot));
}

// ------------------------------------------------------------- dispatch

// The gift avatar: a full-page baked PNG. Static, so it's worth one color
// full-flash; renderCurrent() puts the panel in epd_quality only for this page.
static void renderSmao() {
    canvas.drawPng(SMAO_PNG, SMAO_PNG_LEN, 0, 0);
}

static void renderCurrent(bool cleanClear) {
    bool color = (g_page == PG_SMAO);     // avatar is the only color page
    if (color) M5.Display.setEpdMode(epd_mode_t::epd_quality);
    if (cleanClear) { canvas.fillSprite(WHITE); canvas.pushSprite(0, 0); }
    canvas.fillSprite(WHITE);
    canvas.setTextWrap(false);
    auto dt = M5.Rtc.getDateTime();
    if (g_page == PG_SMAO) renderSmao();
    else if (g_page == PG_README) renderReadme(PG_README, "README");
    else renderReadme(PG_RBX, "内网 README");
    canvas.pushSprite(0, 0);
    g_lastRenderDay = dt.date.date;
    if (color) M5.Display.setEpdMode(epd_mode_t::epd_fastest);
}

// Process one complete document received over BLE.
static void processDoc(const std::string& raw) {
    int page = -1;                          // -1 = not a displayable page → drop body
    size_t pos = 0;
    // consume leading "@KEY value" lines
    while (pos < raw.size() && raw[pos] == '@') {
        size_t nl = raw.find('\n', pos);
        std::string line = raw.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? raw.size() : nl + 1;
        if (line.rfind("@TIME", 0) == 0) setRtcFrom(String(line.c_str() + 5));
        else if (line.rfind("@PAGE", 0) == 0) {
            String p(line.c_str() + 5); p.trim();
            if (p == "readme") page = PG_README;   // public profile README
            else if (p == "rbx") page = PG_RBX;    // optional enterprise-GitHub README
        }
    }
    if (page < 0) return;                    // non-github push: @TIME applied, body dropped
    std::string body = raw.substr(pos);
    uint32_t h = fnv1a(body);
    bool changed = (h != g_hash[page]) || g_doc[page].empty();
    if (changed) { g_doc[page] = body; g_hash[page] = h; }

    auto dt = M5.Rtc.getDateTime();
    snprintf(g_lastUpdate, sizeof(g_lastUpdate), "%02d:%02d", dt.time.hours, dt.time.minutes);
    if (g_txChar && g_bleConnected) {
        char ack[24]; snprintf(ack, sizeof(ack), "OK %s\n", PAGE_NAME[page]);
        g_txChar->setValue((uint8_t*)ack, strlen(ack)); g_txChar->notify();
    }
    if (changed && page == g_page && g_page != PG_SMAO) g_readmePage = 0;  // new body → page 1
    if (changed && page == g_page) renderCurrent(false);
}

// ------------------------------------------------------------- BLE

class RxCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
        NimBLEAttValue v = c->getValue();
        const uint8_t* d = v.data(); size_t n = v.length();
        for (size_t i = 0; i < n; ++i) {
            if (d[i] == 0x04) {                 // end-of-doc → enqueue
                xSemaphoreTake(g_lock, portMAX_DELAY);
                g_queue.push_back(std::move(g_rxAccum));
                xSemaphoreGive(g_lock);
                g_rxAccum.clear();
            } else {
                g_rxAccum.push_back((char)d[i]);
                if (g_rxAccum.size() > MAX_DOC_BYTES) g_rxAccum.clear();
            }
        }
    }
};
class ServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer*, NimBLEConnInfo&) override { g_bleConnected = true; }
    void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override {
        g_bleConnected = false; NimBLEDevice::startAdvertising();
    }
};
static RxCallbacks g_rxCb;
static ServerCallbacks g_serverCb;

static void startBle() {
    NimBLEDevice::init(DEVICE_NAME);
    NimBLEDevice::setMTU(247);
    NimBLEServer* server = NimBLEDevice::createServer();
    server->setCallbacks(&g_serverCb);
    NimBLEService* svc = server->createService(NUS_SERVICE);
    NimBLECharacteristic* rx = svc->createCharacteristic(NUS_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    rx->setCallbacks(&g_rxCb);
    g_txChar = svc->createCharacteristic(NUS_TX, NIMBLE_PROPERTY::NOTIFY);
    svc->start();
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->setName(DEVICE_NAME); adv->addServiceUUID(NUS_SERVICE);
    adv->enableScanResponse(true); adv->start();
}

// ------------------------------------------------------------- lifecycle

void setup() {
    auto cfg = M5.config(); cfg.clear_display = false; M5.begin(cfg);
    Serial.begin(115200);
    M5.Display.setRotation(0);
    canvas.setPsram(true);
    canvas.createSprite(M5.Display.width(), M5.Display.height());
    COL_INK = BLACK; COL_MUTE = M5.Display.color565(150, 140, 120);

    g_lock = xSemaphoreCreateMutex();

    // Default: epd_fastest = monochrome, fast, barely any flicker (color e-ink
    // can only show color via the slow full-flash epd_quality refresh). Button C
    // does a one-shot color refresh of the current page on demand.
    M5.Display.setEpdMode(epd_mode_t::epd_fastest);
    renderCurrent(true);            // boot to the color smao avatar (lock screen)

    startBle();
    Serial.println("[ble] advertising as " DEVICE_NAME);
}

void loop() {
    M5.update();
    bool a = M5.BtnA.wasPressed(), b = M5.BtnB.wasPressed(), c = M5.BtnC.wasPressed();

    if (a) {                                        // A: cycle smao -> readme -> rbx
        g_page = (g_page + 1) % PG_COUNT;
        if (g_page != PG_SMAO) g_readmePage = 0;    // enter a README at the top
        renderCurrent(false);
    } else if (b) {                                 // B: README → next page; else repaint
        if (g_page != PG_SMAO && g_readmeNumPages > 0)
            g_readmePage = (g_readmePage + 1) % g_readmeNumPages;
        renderCurrent(false);
    } else if (c) {                                 // C: one-shot color refresh
        M5.Display.setEpdMode(epd_mode_t::epd_quality);
        renderCurrent(true);
        M5.Display.setEpdMode(epd_mode_t::epd_fastest);
    }

    std::vector<std::string> docs;
    xSemaphoreTake(g_lock, portMAX_DELAY);
    if (!g_queue.empty()) docs.swap(g_queue);
    xSemaphoreGive(g_lock);
    for (auto& d : docs) { Serial.printf("[ble] doc %u bytes\n", (unsigned)d.size()); processDoc(d); }

    delay(50);
}
