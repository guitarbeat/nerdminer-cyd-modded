// "PULSE" theme for the ESP32-2432S028R ("CYD", 320x240 landscape).
//
// A dark, glassy, gauge-driven look: no bitmaps at all, everything is drawn
// from primitives so the palette can be re-tinted at runtime (tap the
// NERDMINER wordmark, top-left, to cycle accent colours).
//
//   MINE    segmented hashrate ring, stat tiles, pool strip
//   MARKET  BTC price, block height, fees, difficulty, halving progress
//   CLOCK   hero desk clock, current KH/s, last-60s hashrate spark
//
// The original theme is kept in esp23_2432s028r_classic.cpp (build the
// ESP32-2432S028R-Classic env, or define CYD_THEME_CLASSIC).
//
// Screens (see "the three screens"): MINE, ODDS, WORLD. /api/screenshot
// renders any of them (and the boot/setup pages) into an offscreen sprite.
#include "displayDriver.h"

#if (defined(ESP32_2432S028R) || defined(ESP32_2432S028_2USB)) && !defined(CYD_THEME_CLASSIC)

#include <TFT_eSPI.h>
#include <TFT_eTouch.h>
#include <WiFi.h>
#include <Preferences.h>
#include "media/myFonts.h"
#include "version.h"
#include "monitor.h"
#include "mining.h"
#include "OpenFontRender.h"
#include <mutex>
#include <SPI.h>
#include "rotation.h"
#include "drivers/storage/nvMemory.h"
#include "drivers/storage/storage.h"
#include "currency.h"
#include "rgbLed.h"
#include "../buzzer.h"
#include "display.h"
#include "utils.h"

#define WIDTH 130
#define HEIGHT 170

extern nvMemory nvMem;
extern monitor_data mMonitor;
extern pool_data pData;
extern DisplayDriver *currentDisplayDriver;
extern bool invertColors;
extern TSettings Settings;
extern unsigned long mPoolUpdate;
extern String readCustomAPName(); // wManager.cpp

OpenFontRender render;
TFT_eSPI tft = TFT_eSPI(); // pins defined in platformio.ini
#ifdef CYD_TOUCH_SHARED_SPI
#if (defined(TFT_RST) && TFT_RST == 12) || defined(TOUCH_CLK) || !defined(TFT_MISO) || TFT_MISO != 12
#error "shared-bus CYD: GPIO12 must be TFT_MISO (not TFT_RST) and the 2.8in TOUCH_* bus pins unset"
#endif
// 2.4" CYD: touch hangs off the display's SPI bus, so use TFT_eSPI's own
// SPIClass. Both libraries wrap every access in beginTransaction(), whose
// HAL lock keeps the touch task and the drawing tasks from interleaving.
TFT_eTouch<TFT_eSPI> touch(tft, ETOUCH_CS, 0xFF, TFT_eSPI::getSPIinstance());
#else
// 2.8" CYD: dedicated touch bus on HSPI (25/32/39).
SPIClass hSPI(HSPI);
TFT_eTouch<TFT_eSPI> touch(tft, ETOUCH_CS, 0xFF, hSPI);
#endif

// ---------------------------------------------------------------- palette --

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

struct ThemePalette {
  const char *name;
  uint16_t bg;
  uint16_t panel;
  uint16_t edge;
  uint16_t track;
  uint16_t text;
  uint16_t dim;
  uint16_t meter;
  uint16_t good;
  uint16_t warn;
  uint16_t bad;
  uint16_t gold;
};

static const ThemePalette THEMES[] = {
  // 0: Instrument Amber (Default) - Bitcoin Amber precision instrument
  { "Instrument Amber", RGB565(8, 10, 14), RGB565(16, 20, 28), RGB565(34, 42, 54), RGB565(24, 30, 40), RGB565(245, 247, 250), RGB565(175, 185, 200), RGB565(247, 147, 26), RGB565(52, 211, 153), RGB565(251, 191, 36), RGB565(248, 113, 113), RGB565(245, 158, 11) },
  // 1: Matrix Phosphor Green - Retro CRT terminal
  { "Matrix Green", RGB565(4, 8, 4), RGB565(8, 20, 10), RGB565(18, 52, 24), RGB565(12, 32, 16), RGB565(220, 252, 231), RGB565(120, 235, 160), RGB565(34, 197, 94), RGB565(74, 222, 128), RGB565(250, 204, 21), RGB565(248, 113, 113), RGB565(245, 158, 11) },
  // 2: Cyber Amber (1980s CRT) - Warm amber monochrome terminal
  { "Cyber Amber", RGB565(10, 8, 4), RGB565(24, 18, 8), RGB565(56, 40, 16), RGB565(36, 26, 12), RGB565(254, 243, 199), RGB565(245, 190, 100), RGB565(245, 158, 11), RGB565(52, 211, 153), RGB565(251, 191, 36), RGB565(248, 113, 113), RGB565(245, 158, 11) },
  // 3: Arcade Neon - Playful classic mod neon
  { "Arcade Neon", RGB565(10, 8, 18), RGB565(22, 16, 38), RGB565(54, 38, 86), RGB565(32, 24, 54), RGB565(245, 243, 255), RGB565(215, 175, 255), RGB565(6, 182, 212), RGB565(52, 211, 153), RGB565(251, 191, 36), RGB565(248, 113, 113), RGB565(236, 72, 153) },
  // 4: Ice Blue (Clean Slate) - Cool slate & ice blue tech
  { "Ice Blue", RGB565(10, 14, 22), RGB565(17, 24, 39), RGB565(35, 48, 68), RGB565(24, 34, 50), RGB565(240, 249, 255), RGB565(160, 225, 255), RGB565(56, 189, 248), RGB565(52, 211, 153), RGB565(251, 191, 36), RGB565(248, 113, 113), RGB565(245, 158, 11) },
  // 5: Minimalist Monochrome - E-ink stark white on black
  { "Monochrome", RGB565(0, 0, 0), RGB565(18, 18, 18), RGB565(48, 48, 48), RGB565(28, 28, 28), RGB565(255, 255, 255), RGB565(195, 195, 195), RGB565(255, 255, 255), RGB565(255, 255, 255), RGB565(200, 200, 200), RGB565(255, 255, 255), RGB565(255, 255, 255) },
};

static const int THEME_COUNT = sizeof(THEMES) / sizeof(THEMES[0]);
static int currentThemeIdx = 0;

static uint16_t C_BG = THEMES[0].bg;
static uint16_t C_PANEL = THEMES[0].panel;
static uint16_t C_EDGE = THEMES[0].edge;
static uint16_t C_TRACK = THEMES[0].track;
static uint16_t C_TEXT = THEMES[0].text;
static uint16_t C_DIM = THEMES[0].dim;
static uint16_t C_GOOD = THEMES[0].good;
static uint16_t C_WARN = THEMES[0].warn;
static uint16_t C_BAD = THEMES[0].bad;
static uint16_t C_GOLD = THEMES[0].gold;
static uint16_t C_METER = THEMES[0].meter;

static int accentIdx = 0;
static uint16_t cAcc = THEMES[0].meter;
static uint16_t cAlt = THEMES[0].meter;

// t = 0..255 blends a -> b
static uint16_t mix565(uint16_t a, uint16_t b, uint8_t t)
{
  int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
  int br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
  int r = ar + ((br - ar) * t) / 255;
  int g = ag + ((bg - ag) * t) / 255;
  int bl = ab + ((bb - ab) * t) / 255;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

// --------------------------------------------------------------- geometry --

#define SCR_W 320
#define SCR_H 240
#define HDR_H 26 // header band; hairline sits on the row below

#define SCR_MINE 0  // unified mining dashboard
#define SCR_ODDS 0  // legacy alias (merged into Mine)
// The WORLD page was retired from the CYD (its numbers live on the web
// dashboard); set CYD_WORLD_SCREEN 1 to build it back in.
#define CYD_WORLD_SCREEN 0
#if CYD_WORLD_SCREEN
#define SCR_WORLD 1 // how do I fit into Bitcoin?
#define SCR_COUNT 2
#else
#define SCR_COUNT 1
#endif

extern volatile uint32_t g_stratumPing;
extern double g_networkDifficulty;
extern bool g_usingFallback;
extern global_data gData;
extern volatile uint32_t valids;

// Screenshots can render as if in another rotation (GET /api/screenshot?rot=N)
// without touching the panel; only while shotOn, so live drawing is unaffected.
static int g_shotRot = -1;
static bool shotOn = false;
void cydSetShotRotation(int r) { g_shotRot = (r >= 0 && r <= 3) ? r : -1; }
static inline bool isPortrait()
{
  int r = (shotOn && g_shotRot >= 0) ? g_shotRot : tft.getRotation();
  return (r == 0 || r == 2);
}

// Mine ring owns most of the upper screen (portrait) / left column (landscape).
// Three layers: outer = speed, middle = best hash digits, inner = its zeros.
// Half-circle dial: the rings sweep 180 degrees over the top, left to right,
// around (gCX, gCY); nothing is drawn below gCY, so the big number sits in the
// dome and the toasts / panels use the full width underneath.
static inline int gCX() { return isPortrait() ? 120 : 104; }
// The arc rises into the top bar, between the trophy badge and the clock.
// Portrait: top edge y=9; at the badge's bottom (y=27) the outer ring spans
// x 60..180 (badge ends x=54) and at the clock's bottom (y=22) it ends at
// x=171 (clock widget starts x=174). Landscape: the badge sits close to the
// dial's centre column, so the top stops at y=17 (outer ring x>=60 at y=27,
// badge ends x=56); the clock is far right, beyond the dial.
static inline int gCY() { return isPortrait() ? 83 : 117; }
static inline int gR()  { return isPortrait() ? 77 : 100; }
static inline int gRI() { return isPortrait() ? 68 : 88; }
static inline int hexR() { return isPortrait() ? 87 : 79; }  // middle ring: centres of the hex cells
#define HEX_N 20

// Hashrate ring
#define G_CX (gCX())
#define G_CY (gCY())
#define G_R (gR())
#define G_RI (gRI())
#define G_SEGS 30
#define G_MAX_KH 1200.0f // full-scale of the ring: 40 KH/s per segment (the CYD runs ~950)

// Bottom strip (pool cells / hashrate history)
#define STRIP_Y 198
#define STRIP_H 38

// --------------------------------------------------------------- UI state --

static int uiScreen = -1;    // screen whose chrome is currently on the panel
static bool uiLive = false;  // false while the boot / setup screens own the panel
static volatile bool g_hudVisible = false; // true while quick-action HUD drawer is open
static float gaugeTarget = 0;
static float gaugeShown = 0;
static uint8_t segLvl[G_SEGS];
// Inner ring: tries this network round (resets at every block)
static float roundTarget = 0;
static float roundShown = 0;
static uint8_t rndLvl[G_SEGS];
static char hexShown[HEX_N]; // middle ring: char drawn per cell (0 = redraw)
static bool rndDrain = false;  // a new block: drain the inner ring to 0 first
// Screen 0 colors: orange = speed, blue (C_GUESS) = guesses this round (inner
// ring + counter), magenta = my best hash (its leading zeros).
#define C_GUESS 0x3CDF // blue (58,154,255): inner ring and the guesses-this-round counter
#define C_BEST 0xFA99  // magenta: my best hash this round
#define C_CYAN 0x07FF  // bright cyan: accepted shares / pool line
// Card fill shared by MINE's lower panel and the ODDS cards: black inside a
// thin gray edge (C_EDGE), so both screens read as one design.
#define C_CARD C_BG
static unsigned long shareFlashUntil = 0;
static uint32_t lastShares = 0;

// history of hashrate for the CLOCK screen (last ~60 seconds)
#define HIST_N 60
#define HIST_EVERY_MS 1000
static float hist[HIST_N];
static uint8_t histCount = 0;
static uint32_t histEpoch = 0;
static unsigned long histLastMs = 0;

// Every widget remembers the "key" it last drew so it only repaints on change.
enum WidgetId
{
  W_HDR_BADGE,
  W_HDR_TIME,
  W_HDR_SUB, // block height + JOB age, small, under the clock
  W_HERO,
  W_TOTAL,
  W_T0, // 4 tiles
  W_T1,
  W_T2,
  W_T3,
  W_P0, // 4 strip cells
  W_P1,
  W_P2,
  W_P3,
  W_PRICE,
  W_BLOCK,
  W_M0, // 3 market tiles
  W_M1,
  W_M2,
  W_HALV,
  W_CANDLES,
  W_HH,
  W_COLON,
  W_MM,
  W_DATE,
  W_C0, // 3 clock tiles
  W_C1,
  W_C2,
  W_CHART,
  W_PROTO_PLOT,
  W_PROTO_FOOT,
  W_ARCH_TOP,
  W_ARCH_ROW0, // up to 6 list rows
  W_ARCH_ROW1,
  W_ARCH_ROW2,
  W_ARCH_ROW3,
  W_ARCH_ROW4,
  W_ARCH_ROW5,
  W_HDR_COIN,
  W_RND_A, // MINE: small round lines around the hero
  W_RND_B,
  W_RND_C,
  W_MP_REC, // MINE panel: zero records
  W_MP_GSS, // MINE panel: guesses this round
  W_CONVEYOR, // MINE: animated mini conveyor machine
  W_ATT_DOTS, // MINE RECENT ATTEMPTS: point layer
  W_ATT_BINS, // MINE RECENT ATTEMPTS: MISS/SHARE/BLOCK bins
  W_ATT_PILLS, // MINE RECENT ATTEMPTS: live share/block target bits on the lane dividers
  W_COUNT
};
static String wkey[W_COUNT];

// ---------------------------------------------------------- output target --
// Everything draws either to the panel or to an offscreen shot.

class DmaWidgetSprite : public TFT_eSprite {
public:
  DmaWidgetSprite(TFT_eSPI *t) : TFT_eSprite(t) {}

  bool initPersistent(int maxW, int maxH) {
    setColorDepth(16);
    void *p = createSprite(maxW, maxH);
    return (p != nullptr);
  }

  void resize(int w, int h) {
    _iwidth  = _dwidth  = _bitwidth = w;
    _iheight = _dheight = h;
    _sx = 0; _sy = 0; _sw = w; _sh = h;
    cursor_x = 0; cursor_y = 0;
    // Clip to the reshaped buffer; the viewport otherwise keeps the
    // createSprite() size (240 wide / 56 tall) and clips or wraps rows.
    setViewport(0, 0, w, h);
    setPivot(w / 2, h / 2);
  }

  uint16_t* getBuffer() { return (uint16_t*)_img8; }
};

static DmaWidgetSprite wgt(&tft); // persistent DMA-ready scratch sprite
static bool wgtReady = false;
// Set while the widget sprite is lent to a TLS handshake. A screenshot that
// runs then must not allocate the sprite again, or the heap loan is undone.
static bool g_tlsLoan = false;
// Mine-screen lock, dropped while a network fetch runs so screenshots and
// the panel are not blocked for the whole HTTPS request.
static std::unique_lock<std::mutex> *s_displayLock = nullptr;
static TFT_eSprite shot = TFT_eSprite(&tft);
static std::mutex g_displayMutex;
static volatile int g_onb = 0;  // onboarding step (OB_*), 0 = off; see "onboarding" below
static int g_lastStatic = 1;    // 1 = loading splash, 2 = Wi-Fi setup screen (repainted after onboarding)
static int g_shotYOffset = 0;
static int g_shotTargetScr = 0;
static bool g_bandOn = false; // drawing a large region band-by-band into wgt (see banded())
static inline int dY(int y) { return (shotOn && !g_bandOn) ? (y - g_shotYOffset) : y; }
static TFT_eSPI &out() { return g_bandOn ? (TFT_eSPI &)wgt : (shotOn ? (TFT_eSPI &)shot : (TFT_eSPI &)tft); }

static bool need(int id, const String &k) { return shotOn || (wkey[id] != k); }
static void done(int id, const String &k) { if (!shotOn) wkey[id] = k; }
static void resetWidgets()
{
  for (int i = 0; i < W_COUNT; i++)
    wkey[i] = "\x01";
}

static int wgtMaxW = 0, wgtMaxH = 0;
static bool wgtAllocFailedLogged = false;

// Allocate the persistent DMA scratch sprite as early as possible (Init),
// before WiFi/TLS fragment the heap. Mine-ring widgets need up to ~86px tall.
static bool ensureWgtReady()
{
  if (wgtReady)
    return true;
  if (g_tlsLoan)
    return false;

  // The buffer is reshaped per widget (resize), so what matters is pixel
  // AREA, not height. Largest widgets: landscape protocol footer 304x44 =
  // 13376 px, portrait clock/market panels ~228x52 / 124x86 hero. 240x56 =
  // 13440 px (~26KB) covers every widget in all rotations; the old 240x90
  // (~43KB) was more than needed.
  const int wantW = 240;
  int wantH = 56;
  const uint32_t maxBlock = ESP.getMaxAllocHeap();
  if (maxBlock > 1024)
  {
    int fitH = (int)((maxBlock - 512) / (wantW * 2));
    if (fitH > 0 && fitH < wantH)
      wantH = fitH;
  }
  while (wantH >= 16)
  {
    if (wgt.initPersistent(wantW, wantH))
    {
      wgtReady = true;
      wgtMaxW = wantW;
      wgtMaxH = wantH;
      if (wantH < 56)
        Serial.printf("[ui] DMA sprite %dx%d (max block %u)\n", wantW, wantH, maxBlock);
      return true;
    }
    wantH -= 8;
  }
  if (!wgtAllocFailedLogged)
  {
    wgtAllocFailedLogged = true;
    Serial.printf("[ui] persistent DMA sprite alloc failed (free %u, max block %u)\n",
                  ESP.getFreeHeap(), ESP.getMaxAllocHeap());
  }
  return false;
}

static bool wBegin(int w, int h, uint16_t bg)
{
  if (!ensureWgtReady())
    return false;
  // Compare area, not each dimension: a 110x76 panel fits a 240x56 buffer.
  if (w <= 0 || h <= 0 || w * h > wgtMaxW * wgtMaxH)
  {
    static uint32_t lastLogged = 0;
    uint32_t key = ((uint32_t)w << 16) | (uint32_t)h;
    if (key != lastLogged)
    {
      lastLogged = key;
      Serial.printf("[ui] widget %dx%d exceeds sprite %dx%d, skipped\n", w, h, wgtMaxW, wgtMaxH);
    }
    return false;
  }
  wgt.resize(w, h);
  wgt.fillSprite(bg);
  return true;
}

// Large regions (chart, clock face, ladder, market hero) used to be cleared on
// the panel with fillRect() and then redrawn, which showed as a flash on
// every refresh. banded() renders the same drawing code into the persistent
// widget sprite in horizontal bands (sized by AREA, so any width fits) and
// pushes each finished band with a blocking pushSprite(): the panel only ever
// receives final pixels. The draw code keeps its absolute screen coordinates;
// a viewport datum on the sprite translates them. Screenshots go through the
// same bands (pushed into the shot slice), so /api/screenshot shows exactly
// what the panel gets.
template <typename F>
static void banded(int x, int y, int w, int h, uint16_t bg, F draw)
{
  if (w <= 0 || h <= 0)
  {
    draw();
    return;
  }
  if (!ensureWgtReady())
  {
    draw();
    return;
  }
  int bandH = (wgtMaxW * wgtMaxH) / w;
  if (bandH > h)
    bandH = h;
  if (bandH < 1)
  {
    draw();
    return;
  }
  g_bandOn = true;
  for (int by = 0; by < h; by += bandH)
  {
    const int bh = (h - by) < bandH ? (h - by) : bandH;
    wgt.resize(w, bh);
    wgt.fillSprite(bg);
    wgt.setViewport(-x, -(y + by), w + x, bh + y + by, true);
    draw();
    wgt.setViewport(0, 0, w, bh);
    if (shotOn)
      wgt.pushToSprite(&shot, x, y + by - g_shotYOffset);
    else
    {
      wgt.pushSprite(x, y + by);
      g_dmaTransferCount++;
    }
  }
  g_bandOn = false;
}

static void wEnd(int x, int y)
{
  if (shotOn)
  {
    wgt.pushToSprite(&shot, x, dY(y));
    return;
  }
  // Blocking push. The SPI DMA path (pushImageDMA + dmaWait) never got its
  // completion on the CYD: the first transfer was queued and the next
  // dmaWait() blocked forever, freezing the Monitor task -- hashrate stuck at
  // 0.00, uptime frozen, screen not updating, stats never saved.
  wgt.pushSprite(x, y);
  g_dmaTransferCount++;
}


// ------------------------------------------------------------ draw helpers --

// fillScreen() is not virtual in TFT_eSPI, so it would ignore sprite targets
static void clearScreen(TFT_eSPI &d)
{
  if (&d == (TFT_eSPI*)&tft) tft.dmaWait();
  d.fillRect(0, 0, d.width(), d.height(), C_BG);
}


static void text(TFT_eSPI &d, const char *s, int x, int y, unsigned size, uint16_t fg, uint16_t bg,
                 Align a = Align::TopLeft)
{
  render.setDrawer(d);
  render.setFontSize(size);
  render.setAlignment(a);
  render.drawString(s, x, y, fg, bg);
}

static int textW(const char *s, unsigned size)
{
  render.setFontSize(size);
  return render.getTextWidth("%s", s);
}

// value + smaller unit, centred on cx
static void textPair(TFT_eSPI &d, int cx, int y, const char *val, const char *unit, unsigned size,
                     uint16_t cv, uint16_t cu, uint16_t bg)
{
  unsigned usz = size > 12 ? size - 3 : size;
  int wv = textW(val, size);
  int wu = textW(unit, usz);
  int x0 = cx - (wv + 4 + wu) / 2;
  text(d, val, x0, y, size, cv, bg);
  text(d, unit, x0 + wv + 4, y + (size - usz), usz, cu, bg);
}

// structural cell: crisp 1px hairline border, flat surface with rounded corners
static void panel(TFT_eSPI &d, int x, int y, int w, int h, int r, uint16_t fill, uint16_t edge, uint16_t behind)
{
  int py = (&d == (TFT_eSPI*)&wgt) ? y : dY(y);
  d.fillRoundRect(x, py, w, h, r, fill);
  d.drawRoundRect(x, py, w, h, r, edge);
  (void)behind;
}

// horizontal gradient bar (alt -> accent) with softly rounded ends
static void gradBar(TFT_eSPI &d, int x, int y, int w, int h, uint16_t bg)
{
  int gy = dY(y);
  for (int i = 0; i < w; i++)
  {
    int inset = 0;
    int e = i < w - 1 - i ? i : w - 1 - i; // distance to nearest end
    if (h >= 6)
      inset = e < 1 ? 2 : (e < 3 ? 1 : 0);
    uint16_t c = mix565(cAlt, cAcc, (uint8_t)(w > 1 ? i * 255 / (w - 1) : 255));
    d.drawFastVLine(x + i, gy + inset, h - 2 * inset, c);
  }
  (void)bg;
}

static String commas(const String &s)
{
  int n = s.length();
  for (int i = 0; i < n; i++)
    if (!isDigit(s[i]))
      return s;
  String o;
  for (int i = 0; i < n; i++)
  {
    o += s[i];
    int rem = n - 1 - i;
    if (rem > 0 && rem % 3 == 0)
      o += ',';
  }
  return o;
}

static String fmtPrice(const String &s)
{
  // btcPrice is "<ascii prefix><digits>". ASCII prefix only: this font has
  // no glyphs for the pound/euro/yen signs (or a middle dot) and draws boxes.
  int i = 0;
  while (i < (int)s.length() && !isdigit((unsigned char)s[i]))
    i++;
  String digits = s.substring(i);
  if (digits.toInt() <= 0)
    return "--";
  return String(currencyFor(Settings.Currency).prefix) + commas(digits);
}


static String fmtUptime(const String &s)
{
  int d = 0, h = 0, m = 0, sec = 0;
  sscanf(s.c_str(), "%d %d:%d:%d", &d, &h, &m, &sec);
  char b[16];
  if (d > 0)
    snprintf(b, sizeof(b), "%dd %02dh", d, h);
  else
    snprintf(b, sizeof(b), "%02d:%02d:%02d", h, m, sec);
  return String(b);
}


// "233.8 GH" style humanised count of total hashes (input in MH).
static String fmtHashCount(const String &mhashes)
{
  double h = mhashes.toDouble() * 1e6;
  static const char *u[] = {"H", "KH", "MH", "GH", "TH", "PH"};
  int i = 0;
  while (h >= 1000.0 && i < 5)
  {
    h /= 1000.0;
    i++;
  }
  char b[24];
  if (i == 0)
    snprintf(b, sizeof(b), "%.0f H", h);
  else
    snprintf(b, sizeof(b), h >= 100 ? "%.1f %s" : "%.2f %s", h, u[i]);
  return String(b);
}

static String fmtHashCountU64(uint64_t rawHashes)
{
  double h = (double)rawHashes;
  static const char *u[] = {"H", "KH", "MH", "GH", "TH", "PH"};
  int i = 0;
  while (h >= 1000.0 && i < 5)
  {
    h /= 1000.0;
    i++;
  }
  char b[24];
  if (i == 0)
    snprintf(b, sizeof(b), "%.0f H", h);
  else
    snprintf(b, sizeof(b), h >= 100 ? "%.1f %s" : "%.2f %s", h, u[i]);
  return String(b);
}

static String fmtBlockTime(uint32_t sec)
{
  uint32_t m = sec / 60;
  uint32_t s = sec % 60;
  char b[16];
  if (m >= 60)
  {
    uint32_t h = m / 60;
    m = m % 60;
    snprintf(b, sizeof(b), "%uh%02um", h, m);
  }
  else
  {
    snprintf(b, sizeof(b), "%02u:%02u", m, s);
  }
  return String(b);
}


static String fmtTotalHashes(const String &mhashes)
{
  double m = mhashes.toDouble();
  if (m >= 1000.0)
  {
    char b[32];
    snprintf(b, sizeof(b), "%.2f Billion", m / 1000.0);
    return String(b);
  }
  else if (m > 0.0)
  {
    char b[32];
    snprintf(b, sizeof(b), "%.1f Million", m);
    return String(b);
  }
  return "0 Hashes";
}

static String fmt12HourTime(const String &t24)
{
  int h = 0, m = 0, s = 0;
  if (sscanf(t24.c_str(), "%d:%d:%d", &h, &m, &s) < 2)
  {
    if (sscanf(t24.c_str(), "%d:%d", &h, &m) < 2)
      return t24.length() ? t24 : String("--");
  }
  const char *period = (h >= 12) ? "PM" : "AM";
  int h12 = h % 12;
  if (h12 == 0) h12 = 12;
  char buf[16];
  snprintf(buf, sizeof(buf), "%d:%02d %s", h12, m, period);
  return String(buf);
}

// 12x12 vector trophy icon
static void drawTrophy(TFT_eSPI &d, int x, int y, uint16_t col)
{
  d.fillRect(x + 2, y, 8, 4, col);
  d.fillTriangle(x + 2, y + 4, x + 9, y + 4, x + 5, y + 7, col);
  d.fillTriangle(x + 3, y + 4, x + 8, y + 4, x + 6, y + 7, col);
  d.fillRect(x + 5, y + 7, 2, 3, col);
  d.fillRect(x + 2, y + 10, 8, 2, col);
  d.drawPixel(x + 1, y + 1, col); d.drawPixel(x, y + 2, col); d.drawPixel(x + 1, y + 3, col);
  d.drawPixel(x + 10, y + 1, col); d.drawPixel(x + 11, y + 2, col); d.drawPixel(x + 10, y + 3, col);
}

// Caption: muted, small, shrinks to fit maxW. A few words only.
static uint16_t capColor() { return mix565(C_DIM, C_PANEL, 70); }
static void caption(TFT_eSPI &d, const char *s, int x, int y, int maxW, Align a = Align::TopLeft,
                    uint16_t bg = 0xFFFF, uint16_t fg = 0xFFFF)
{
  if (bg == 0xFFFF) bg = C_PANEL;
  if (fg == 0xFFFF) fg = capColor();
  unsigned sz = 10;
  while (sz > 8 && textW(s, sz) > maxW)
    sz--;
  text(d, s, x, y, sz, fg, bg, a);
}

// 10x16 thermometer: tube outline, filled bulb, mercury column
static void drawThermoIcon(TFT_eSPI &d, int x, int y, uint16_t col)
{
  d.drawRoundRect(x + 2, y, 6, 12, 3, col);
  d.fillCircle(x + 5, y + 12, 4, col);
  d.fillRect(x + 4, y + 5, 2, 7, col);
  d.drawFastHLine(x + 8, y + 3, 2, col);
  d.drawFastHLine(x + 8, y + 6, 2, col);
}

// 14x14 clock face with tick marks
static void drawClockIcon(TFT_eSPI &d, int x, int y, uint16_t col)
{
  d.drawCircle(x + 7, y + 7, 6, col);
  d.drawCircle(x + 7, y + 7, 7, col);
  d.drawFastVLine(x + 7, y + 3, 5, col);
  d.drawFastHLine(x + 7, y + 7, 4, col);
}

// 14x14 "block": a cube drawn as front square + top/side faces
static void drawBlockIcon(TFT_eSPI &d, int x, int y, uint16_t col)
{
  d.drawRect(x, y + 4, 10, 10, col);
  d.drawLine(x, y + 4, x + 4, y, col);
  d.drawLine(x + 10, y + 4, x + 14, y, col);
  d.drawLine(x + 4, y, x + 14, y, col);
  d.drawLine(x + 14, y, x + 14, y + 10, col);
  d.drawLine(x + 10, y + 14, x + 14, y + 10, col);
}


// Plain count: 163.8B, 180.6M, 12.3K (no unit jargon)
static void fmtDiff(double v, char *b, size_t n);
static String fmtCount(double v);

// "164B" -> "billion" (the word for a fmtCount/fmtDiff suffix)
static const char *suffixWord(const String &v)
{
  if (!v.length()) return "";
  switch (v[v.length() - 1])
  {
  case 'K': return "thousand";
  case 'M': return "million";
  case 'B': return "billion";
  case 'T': return "trillion";
  case 'Q': return "quadrillion";
  default: return "";
  }
}

// Average wait for this miner to find a block: value + unit ("19T", "trillion yrs")
static void fmtWait(double sec, String &val, String &unit)
{
  char b[16];
  if (!(sec > 0)) { val = "--"; unit = ""; return; }
  if (sec < 5400) { snprintf(b, sizeof(b), "%.0f", sec / 60); unit = "minutes"; }
  else if (sec < 172800) { snprintf(b, sizeof(b), "%.0f", sec / 3600); unit = "hours"; }
  else if (sec < 31557600.0 * 2) { snprintf(b, sizeof(b), "%.0f", sec / 86400); unit = "days"; }
  else
  {
    double y = sec / 31557600.0;
    String c = fmtCount(y);
    const char *w = suffixWord(c);
    if (w[0])
    {
      c.remove(c.length() - 1); // "19.3B" -> "19.3" + "billion yrs"
      unit = String(w) + " yrs";
    }
    else
      unit = "years";
    val = c;
    return;
  }
  val = b;
}

// "59s ago", "12m ago", "1h05m ago"
static String fmtAgo(uint32_t sec)
{
  char b[16];
  if (sec < 60) snprintf(b, sizeof(b), "%us ago", (unsigned)sec);
  else if (sec < 3600) snprintf(b, sizeof(b), "%um ago", (unsigned)(sec / 60));
  else snprintf(b, sizeof(b), "%uh%02um ago", (unsigned)(sec / 3600), (unsigned)((sec / 60) % 60));
  return String(b);
}

// Strip cell: icon on the left, tiny LABEL over the value.
// icon: 0 block, 1 clock, 2 thermometer, 3 status dot, 4 check, 5 pie, 6 puzzle piece
static void drawIconCell(int id, int x, int y, int cw, int ch, int icon, const char *label, const char *value,
                         uint16_t vCol, uint16_t iCol)
{
  char k[64];
  snprintf(k, sizeof(k), "ic|%d|%s|%s|%u|%u|%d", icon, label, value, vCol, iCol, cw);
  if (!need(id, k))
    return;
  if (!wBegin(cw, ch, C_PANEL))
    return;
  const int iy = (ch - 15) / 2;
  if (icon == 0) drawBlockIcon(wgt, 4, iy, iCol);
  else if (icon == 1) drawClockIcon(wgt, 3, iy, iCol);
  else if (icon == 2) drawThermoIcon(wgt, 5, iy - 1, iCol);
  else if (icon == 3) wgt.fillCircle(9, ch / 2, 4, iCol);
  else if (icon == 6)
  { // puzzle piece = a job from the pool (filled when it just arrived)
    const int px = 3, py = iy + 3;
    wgt.drawRect(px, py, 11, 11, iCol);
    wgt.fillCircle(px + 5, py - 1, 2, iCol);  // knob on top
    wgt.fillCircle(px + 12, py + 5, 2, iCol); // knob on the right
    if (iCol == C_METER)
      wgt.fillRect(px + 2, py + 2, 7, 7, iCol);
  }
  else if (icon == 5)
  { // the world (circle) and your sliver of it
    wgt.drawCircle(9, ch / 2, 7, C_DIM);
    wgt.drawLine(9, ch / 2, 9, ch / 2 - 7, iCol);
    wgt.drawLine(9, ch / 2, 10, ch / 2 - 7, iCol);
  }
  else
  { // check mark: "accepted"
    wgt.drawLine(3, iy + 8, 7, iy + 12, iCol); wgt.drawLine(3, iy + 9, 7, iy + 13, iCol);
    wgt.drawLine(7, iy + 12, 15, iy + 2, iCol); wgt.drawLine(7, iy + 13, 15, iy + 3, iCol);
  }
  const int tx = 21;
  const int top = (ch - 22) / 2;
  text(wgt, label, tx, top, 8, C_DIM, C_PANEL);
  unsigned vs = 12;
  while (vs > 9 && textW(value, vs) > cw - tx - 2)
    vs--;
  text(wgt, value, tx, top + (ch < 28 ? 8 : 10), vs, vCol, C_PANEL); // short cells: room for descenders (g in "ago")
  wEnd(x, y);
  done(id, k);
}

static String fmtCount(double v)
{
  static const char *u[] = {"", "K", "M", "B", "T", "Q"};
  int i = 0;
  while (v >= 1000.0 && i < 5) { v /= 1000.0; i++; }
  char b[16];
  if (i == 0) snprintf(b, sizeof(b), "%.0f", v);
  else snprintf(b, sizeof(b), v >= 100 ? "%.0f%s" : "%.1f%s", v, u[i]);
  return String(b);
}

static const char *wifiSignalLabel(int rssi)
{
  if (rssi > -55) return "Excellent";
  if (rssi > -67) return "Good";
  if (rssi > -80) return "Fair";
  return "Weak";
}

static int wifiBars()
{
  if (WiFi.status() != WL_CONNECTED)
    return 0;
  int r = WiFi.RSSI();
  return r > -55 ? 4 : r > -65 ? 3
                   : r > -75   ? 2
                   : r > -85   ? 1
                               : 0;
}

static float lastKh = 0;

// The firmware never sets NM_hashing itself (status stays NM_Connecting once
// WiFi is up), so derive what the header shows from what is actually happening.
static int uiStatus()
{
  if (mMonitor.NerdStatus == NM_waitingConfig)
    return NM_waitingConfig;
  return (WiFi.status() == WL_CONNECTED && lastKh > 0) ? NM_hashing : NM_Connecting;
}

static void noteHashrate(float kh)
{
  lastKh = kh;
  unsigned long now = millis();
  if (histCount != 0 && now - histLastMs < HIST_EVERY_MS)
    return;
  histLastMs = now;
  if (histCount < HIST_N)
    hist[histCount++] = kh;
  else
  {
    memmove(hist, hist + 1, (HIST_N - 1) * sizeof(float));
    hist[HIST_N - 1] = kh;
  }
  histEpoch++;
}

// -------------------------------------------------------------- gauge ring --

static void gaugeDraw(TFT_eSPI &d, float v)
{
  if (&d == (TFT_eSPI*)&tft) tft.dmaWait();
  float pos = v * G_SEGS;
  int cy = dY(G_CY);
  for (int i = 0; i < G_SEGS; i++)
  {
    float f = pos - i;
    uint8_t lvl = f >= 1.0f ? 4 : (f <= 0.05f ? 0 : 1 + (int)(f * 3.0f)); // 0, 1..3 (partial), 4
    if (!shotOn && lvl == segLvl[i])
      continue;
    // CarCYD-style zone coloring: last ~20% transitions warm→red (redline)
    uint16_t mCol = (i >= 27) ? C_BAD : (i >= 24 ? C_WARN : C_METER);
    uint16_t tCol = mix565(C_BG, C_METER, 56); // unreached segments stay dim, including the redline zone
    uint16_t col = lvl == 0 ? tCol : (lvl == 4 ? mCol : mix565(tCol, mCol, lvl * 64));
    int a0 = 90 + i * 6; // 180 degree sweep: 9 o'clock over the top to 3 o'clock
    d.drawArc(G_CX, cy, G_R, G_RI, a0, a0 + 5, col, C_BG, true);
    if (!shotOn)
      segLvl[i] = lvl;
  }
}

// Leading hex zeros of the last winning block hash (what a block needs).
static int winnerZeros()
{
  int z = 0;
  while (z < 64 && g_lastWinnerHashHex[z] == '0') z++;
  return z;
}

// Angle (drawArc convention: 0 = 6 o'clock, clockwise) of middle/inner cell i.
static inline float hexAng(int i) { return 90.0f + (i + 0.5f) * (180.0f / HEX_N); }

// Inner ring (thin, 20 segments under the 20 hex cells): v = guesses this
// round in 20ths of a typical block's worth (coin's block time) at the average speed
// (0..20, capped full). Dim blue track, lit segments blue.
static inline int rR()  { return isPortrait() ? 78 : 70; }
static inline int rRI() { return isPortrait() ? 73 : 66; }
static void roundRingDraw(TFT_eSPI &d, float v, int need)
{
  (void)d; (void)v; (void)need;
  return; // inner blue guesses ring removed per user request (simplified dial)
  if (&d == (TFT_eSPI*)&tft) tft.dmaWait();
  if (!(v > 0)) v = 0;
  need = HEX_N; // the whole track is shown
  const uint16_t trk = mix565(C_BG, C_GUESS, 60);
  int cy = dY(G_CY);
  for (int i = 0; i < HEX_N; i++)
  {
    float f = v - i;
    uint8_t lvl = f >= 1.0f ? 4 : (f <= 0.05f ? 0 : 1 + (int)(f * 3.0f));
    if (lvl == 0 && i >= need) lvl = 9; // past what a block needs: no track
    if (!shotOn && lvl == rndLvl[i])
      continue;
    uint16_t col = lvl == 9 ? C_BG : lvl == 0 ? trk : lvl < 4 ? mix565(trk, C_GUESS, lvl * 64) : C_GUESS;
    const float step = 180.0f / HEX_N;
    int a0 = (int)(90.0f + i * step + 1.0f);
    d.drawArc(G_CX, cy, rR(), rRI(), a0, (int)(90.0f + (i + 1) * step - 1.0f), col, C_BG, true);
    if (!shotOn)
      rndLvl[i] = lvl;
  }
}

// Job-age ring: thin arc just inside the speed ring, same 180 degree sweep.
// Fills as the current pool job ages (seconds since the last mining.notify)
// and empties on each new job; past JOB_RING_FULL_S the whole ring turns the
// stale tint. Same look as the old inner guesses ring (dim blue track, blue
// lit cells, 20 cells). Redraw: at most once a second, and only cells whose
// level changed (cache jobLvl); a new job repaints the cells that empty.
#define JOB_RING_N 20
#define JOB_RING_FULL_S 60
static uint8_t jobLvl[JOB_RING_N];
static bool jobRingDirty = true;     // cache invalid: next call checks every cell
static uint32_t jobRingOverlap = 0;  // cells crossing the hero box (repainted after it)
static int jobRingOvlP = -1;
static inline int jRR()  { return isPortrait() ? 66 : 85; } // outer radius (speed ring inner = 68 / 88)
static inline int jRRI() { return isPortrait() ? 63 : 82; }
static void jobRingInvalidate() { memset(jobLvl, 0xFF, sizeof(jobLvl)); jobRingDirty = true; }
// Cells whose arc passes through rect (x,y,w,h): computed once per orientation.
static uint32_t jobRingCellsIn(int x, int y, int w, int h)
{
  uint32_t m = 0;
  const float step = 180.0f / JOB_RING_N;
  for (int i = 0; i < JOB_RING_N; i++)
    for (int k = 0; k <= 4 && !(m & (1u << i)); k++)
    {
      const float a = (90.0f + i * step + k * step / 4.0f) * (float)M_PI / 180.0f;
      for (int rr = jRRI(); rr <= jRR(); rr++)
      {
        const int px = G_CX - (int)lroundf(rr * sinf(a)), py = G_CY + (int)lroundf(rr * cosf(a));
        if (px >= x && px < x + w && py >= y && py < y + h) { m |= 1u << i; break; }
      }
    }
  return m;
}
static void jobRingDraw(TFT_eSPI &d)
{
  if (isPortrait()) return; // portrait: unexplained inner blue arc removed (single-purpose gauge)
  const long age = lastJobAgeSec(); // -1 = no job yet
  static long lastAge = -2;
  if (!shotOn && !jobRingDirty && age == lastAge)
    return; // once a second at most: the value only changes per second
  if (!shotOn) lastAge = age;
  if (&d == (TFT_eSPI*)&tft) tft.dmaWait();
  const bool stale = age >= JOB_RING_FULL_S;
  const float v = age <= 0 ? 0.0f : (float)age * JOB_RING_N / JOB_RING_FULL_S;
  const uint16_t trk = mix565(C_BG, C_GUESS, 60);
  const int cy = dY(G_CY);
  const float step = 180.0f / JOB_RING_N;
  for (int i = 0; i < JOB_RING_N; i++)
  {
    const float f = v - i;
    uint8_t lvl = stale ? 5 : (f >= 1.0f ? 4 : (f <= 0.05f ? 0 : 1 + (int)(f * 3.0f)));
    if (!shotOn && lvl == jobLvl[i])
      continue; // delta only: unchanged cells are not touched
    const uint16_t col = lvl == 5 ? C_BAD : lvl == 0 ? trk : lvl < 4 ? mix565(trk, C_GUESS, lvl * 64) : C_GUESS;
    const int a0 = (int)(90.0f + i * step + 1.0f);
    d.drawArc(G_CX, cy, jRR(), jRRI(), a0, (int)(90.0f + (i + 1) * step - 1.0f), col, C_BG, true);
    if (!shotOn)
      jobLvl[i] = lvl;
  }
  if (!shotOn) jobRingDirty = false;
}

// Middle ring: the best hash this round, printed order, one hex digit per
// cell around the dial. Leading zeros are orange cells; the rest stay dim.
static void hexRingDraw(const String &hex)
{
  (void)hex;
  return; // middle hex-digit ring removed per user request (simplified dial)
  const bool P = isPortrait();
  const int cs = 11, r = hexR();
  bool lead = true;
  for (int i = 0; i < HEX_N; i++)
  {
    const char c = i < (int)hex.length() ? hex[i] : '-';
    const bool z = lead && c == '0';
    if (c != '0') lead = false;
    const char key = z ? 'Z' : c; // a lit zero and a plain one look different
    if (!shotOn && hexShown[i] == key)
      continue;
    const float a = hexAng(i) * (float)M_PI / 180.0f;
    const int x = G_CX - (int)lroundf(r * sinf(a)) - cs / 2;
    const int y = G_CY + (int)lroundf(r * cosf(a)) - cs / 2;
    if (!wBegin(cs, cs, C_BG))
      continue;
    const char t[2] = {c, 0};
    if (z)
    {
      wgt.fillRoundRect(0, 0, cs, cs, 2, C_BEST);
      text(wgt, t, cs / 2, -2, 9, TFT_BLACK, C_BEST, Align::TopCenter);
    }
    else
      text(wgt, t, cs / 2, -2, 9, c == '-' ? mix565(C_BG, C_DIM, 110) : mix565(C_BG, C_DIM, 170), C_BG, Align::TopCenter);
    wEnd(x, y);
    if (!shotOn)
      hexShown[i] = key;
  }
  (void)P;
}

// ------------------------------------------------------------------ header --

struct HdrV
{
  String time;
  String time12;
  String blocks;
  String netHeight; // network block height being mined (thin header, left)
  String job;       // seconds since the last mining.notify job (under the clock)
  String coin;      // active pool's coin symbol, e.g. "EMB" / "BTC" (header, left, large)
  String poolHost;  // active pool host without the port (header, left, small)
  bool fallback;    // true when active on secondary fallback pool
  String ip;
  int bars;
  int status;
  int screen; // current screen index (0-3) for nav dots
};

// Pool name for the header: the first meaningful label of the host -- drop a
// leading "stratum."/"pool."/"mine." and everything from the next dot
// (domain + TLD), e.g. stratum.shears.co.uk -> "shears", public-pool.io ->
// "public-pool". fits(name, size) says whether it fits; tried in order:
// full label at sizeHi..sizeLo, then (general rule) its first hyphen part
// ("public-pool" -> "public") at sizeHi..sizeLo, then clip with ".." at sizeLo.
template <typename Fits>
static String shortPoolHost(const String &host, unsigned sizeHi, unsigned sizeLo, unsigned *size, Fits fits)
{
  *size = sizeLo;
  if (!host.length()) return String("--");
  String s = host;
  for (const char *pre : {"stratum.", "pool.", "mine."})
    if (s.startsWith(pre) && s.length() > strlen(pre)) { s = s.substring(strlen(pre)); break; }
  int dot = s.indexOf('.');
  if (dot > 0) s = s.substring(0, dot);
  String cand[2] = {s, s};
  int hy = s.indexOf('-');
  if (hy > 0) cand[1] = s.substring(0, hy);
  for (int c = 0; c < (hy > 0 ? 2 : 1); c++)
    for (unsigned z = sizeHi; z >= sizeLo && z > 0; z--)
      if (fits(cand[c], z)) { *size = z; return cand[c]; }
  String t = cand[0];
  while (t.length() > 1 && !fits(t + "..", sizeLo)) t.remove(t.length() - 1);
  return t + "..";
}

// First x the speed ring's left arm may touch on screen row y (its outer
// radius, minus 1 px for the anti-aliased edge: matches the panel's first
// faint ring pixel); a large value where the ring doesn't reach.
static int dialLeftX(int y)
{
  const int R = G_R, dy = G_CY - y;
  if (dy < 0 || dy >= R) return 10000;
  return G_CX - (int)ceilf(sqrtf((float)(R * R - dy * dy))) - 1;
}

// wEnd() for a widget whose right edge must follow the dial's curve: each
// row is pushed only up to 1 px left of the ring, so the widget's background
// never erases ring pixels (rows of equal width go out in one push).
static void wEndLeftOfDial(int x, int y, int w, int h)
{
  if (shotOn) { wEnd(x, y); return; } // the capture draws the ring afterwards
  int r0 = 0;
  while (r0 < h)
  {
    int wr = dialLeftX(y + r0) - 1 - x;
    if (wr > w) wr = w;
    int r1 = r0 + 1;
    while (r1 < h)
    {
      int w2 = dialLeftX(y + r1) - 1 - x;
      if (w2 > w) w2 = w;
      if (w2 != wr) break;
      r1++;
    }
    if (wr > 0) wgt.pushSprite(x, y + r0, 0, r0, wr, r1 - r0);
    r0 = r1;
  }
  g_dmaTransferCount++;
}

static void drawHeader(const HdrV &h)
{
  const bool P = isPortrait();
  const int bx = P ? 6 : 8;
  // Clock widget kept narrow and short so it never covers the dial's arc
  // (which now rises into the bar): x 174..233 / 252..311, y 2..22.
  const int tx = P ? 174 : 252;
  const int wBadge = 48, hBadge = 22;
  const int wClock = 60, hClock = 21;

  // Left: the active coin large (gold) with the shortened pool host under it.
  // Keyed on coin|host only, so it repaints on a pool switch, not per second.
  (void)wBadge; (void)hBadge;
  // The badge's right edge follows the dial's left arm (wEndLeftOfDial), so
  // the pool name gets all the free width on its rows: ~63 px at its
  // baseline, ~59 px at its descender row (measured on the panel).
  const int wCoin = 66, hCoin = 27, yCoin = 2, yPool = 11; // pool stays put (lower rows hit the gauge curve and shorten it)
  String kCoin = "hcoin|" + h.coin + "|" + h.poolHost + "|" + (P ? "P" : "L");
  if (h.fallback) kCoin += "|FB";
  if (need(W_HDR_BADGE, kCoin))
  {
    if (wBegin(wCoin, hCoin, C_BG))
    {
      String c = h.coin.length() ? h.coin : String("--");
      unsigned cs = 16;
      while (cs > 10 && textW(c.c_str(), cs) > wCoin - 2) cs--;
      text(wgt, c.c_str(), 0, isPortrait() ? -5 : -3, cs, C_GOLD, C_BG); // portrait: BTC 2 px higher -> ~2 px more gap above the pool
      if (h.fallback)
      {
        int cw = textW(c.c_str(), cs);
        int fbx = cw + 3;
        if (fbx + 18 <= wCoin)
        {
          wgt.fillRoundRect(fbx, 0, 18, 11, 2, C_WARN);
          text(wgt, "FB", fbx + 9, 1, 10, C_BG, C_WARN, Align::TopCenter);
        }
      }
      // Fit test on the real rendering: draw the candidate into the pool rows
      // of the sprite and check every row's rightmost inked pixel against the
      // ring on that screen row (1 px of air). Runs only on a coin/pool change.
      const int pr0 = 14; // pool rows: 14..hCoin-1 (the coin ends above)
      auto fits = [&](const String &t, unsigned z) {
        wgt.fillRect(0, pr0, wCoin, hCoin - pr0, C_BG);
        text(wgt, t.c_str(), 0, yPool, z, C_TEXT, C_BG);
        for (int r = pr0; r < hCoin; r++)
        {
          int xr = -1;
          for (int x = wCoin - 1; x >= 0; x--)
            if (wgt.readPixel(x, r) != C_BG) { xr = x; break; }
          if (xr < 0) continue;
          if (xr >= wCoin - 1) return false;                         // cut by the sprite
          if (bx + xr > dialLeftX(yCoin + r) - 2) return false;      // touches the ring
        }
        return true;
      };
      unsigned ps = 12;
      String ph = shortPoolHost(h.poolHost, 12, 11, &ps, fits);
      wgt.fillRect(0, pr0, wCoin, hCoin - pr0, C_BG);
      text(wgt, ph.c_str(), 0, yPool, ps, h.fallback ? C_WARN : mix565(C_TEXT, C_BG, 40), C_BG);
      wEndLeftOfDial(bx, yCoin, wCoin, hCoin);
      done(W_HDR_BADGE, kCoin);
    }
  }

  // Under the clock: the network height being mined (gold, size 12 -> 10 if
  // it must fit). The job age is the inner ring of the dial (jobRingDraw).
  const int wSub = 50, hSub = 14;
  String kSub = "hsub|" + h.netHeight + "|" + (P ? "P" : "L");
  if (need(W_HDR_SUB, kSub))
  {
    if (wBegin(wSub, hSub, C_BG))
    {
      String bn = h.netHeight == "--" ? String("#--") : "#" + h.netHeight;
      unsigned bs = 12;
      while (bs > 10 && textW(bn.c_str(), bs) > wSub - 1) bs--;
      text(wgt, bn.c_str(), wSub - 1, -2, bs, C_GOLD, C_BG, Align::TopRight);
      wEnd(tx + wClock - wSub, 2 + hClock + 1);
      done(W_HDR_SUB, kSub);
    }
  }

  // Top-right 12-hour clock (x=174/252, y=2, w=60, h=21); same text spot as before
  String kClock = "hclk|" + h.time12 + "|" + (P ? "P" : "L");
  if (need(W_HDR_TIME, kClock))
  {
    if (wBegin(wClock, hClock, C_BG))
    {
      unsigned cs = 13;
      while (cs > 10 && textW(h.time12.c_str(), cs) > wClock - 2) cs--;
      text(wgt, h.time12.c_str(), wClock - 2, 5, cs, C_TEXT, C_BG, Align::TopRight);
      wEnd(tx, 2);
      done(W_HDR_TIME, kClock);
    }
  }
}

static void drawPulse(unsigned long frame)
{
  // No-op: eliminated distracting pulsing dot
}

// ===================================================== the three screens ==
// Each screen answers one question for someone new to Bitcoin mining:
//   MINE  - what is my miner doing right now?   (speed dial, last minute, proofs, pool)
//   ODDS  - how close am I to winning a block?  (share ladder, odds, the race)
//   WORLD - how does my miner fit into Bitcoin? (you vs everyone, puzzle, halving)
// Static frames are drawn once per screen/rotation (ensureChrome); each value
// is a keyed widget that is only repainted when its text changes, through the
// widget sprite (wBegin/wEnd) or banded() for large regions, so the panel
// never shows a clear-then-draw flash.

// ---------------------------------------------------------- shared pieces --

static String fmtReward(float r)
{
  String s = String(r, 4);
  while (s.endsWith("0")) s.remove(s.length() - 1);
  if (s.endsWith(".")) s.remove(s.length() - 1);
  return s;
}

static void drawRewardRightD(TFT_eSPI &d, int xr, int y, unsigned sz, const String &a, const String &b)
{
  int wa = textW(a.c_str(), sz), wb = textW(b.c_str(), sz);
  const int aw = 14;
  int x0 = xr - (wa + aw + wb);
  text(d, a.c_str(), x0, dY(y), sz, C_DIM, C_PANEL);
  int ax = x0 + wa + 3, ay = dY(y + sz / 2);
  d.drawFastHLine(ax, ay, 7, C_DIM);
  d.fillTriangle(ax + 6, ay - 3, ax + 6, ay + 3, ax + 9, ay, C_DIM);
  text(d, b.c_str(), x0 + wa + aw, dY(y), sz, C_GOLD, C_PANEL);
}


// Crisp lightning bolt glyph (12x18)
static void drawBolt(TFT_eSPI &d, int x, int y, uint16_t col)
{
  d.fillTriangle(x + 7, y, x + 1, y + 9, x + 6, y + 7, col);
  d.fillTriangle(x + 1, y + 9, x + 6, y + 9, x + 6, y + 7, col);
  d.fillTriangle(x + 6, y + 9, x + 6, y + 7, x + 11, y + 7, col);
  d.fillTriangle(x + 6, y + 9, x + 11, y + 7, x + 5, y + 17, col);
}

// Bottom 3-cell strip, same place on every screen.
struct Rect { int x, y, w, h; };
static Rect stripRect() { return isPortrait() ? Rect{6, 285, 228, 32} : Rect{8, 202, 304, 34}; }

static void chromeStrip3(TFT_eSPI &d)
{
  const Rect r = stripRect();
  panel(d, r.x, r.y, r.w, r.h, 6, C_PANEL, C_EDGE, C_BG);
  for (int i = 1; i < 3; i++)
    d.drawFastVLine(r.x + (r.w * i) / 3, dY(r.y) + 6, r.h - 12, C_EDGE);
}

static void stripCell(int i, int icon, const char *label, const char *value, uint16_t vCol, uint16_t iCol)
{
  const Rect r = stripRect();
  const int cw = r.w / 3 - 4, ch = r.h - 6;
  drawIconCell(W_P0 + i, r.x + (r.w * i) / 3 + 2, r.y + 3, cw, ch, icon, label, value, vCol, iCol);
}

// Two-line card: LABEL (muted) / value + unit word (muted), optional log bar.
static void drawCardRow(int id, int x, int y, int w, int h, const char *label, const char *value,
                        uint16_t valCol, const char *unit, float bar = -1)
{
  char k[96];
  snprintf(k, sizeof(k), "cr|%s|%s|%u|%s|%d|%d", label, value, valCol, unit, (int)(bar * 100), w);
  if (!need(id, k))
    return;
  if (!wBegin(w, h, C_BG))
    return;
  panel(wgt, 0, 0, w, h, 6, C_CARD, C_EDGE, C_BG);
  text(wgt, label, 7, 3, 9, C_DIM, C_CARD);
  const int vy = bar >= 0 ? 14 : 15;
  unsigned vs = bar >= 0 ? 13 : 15;
  while (vs > 11 && textW(value, vs) > w - 14)
    vs--;
  text(wgt, value, 7, vy, vs, valCol, C_CARD);
  if (unit && unit[0])
  {
    int ux = 7 + textW(value, vs) + 4;
    caption(wgt, unit, ux, vy + (vs - 9), w - ux - 4, Align::TopLeft, C_CARD);
  }
  if (bar >= 0)
  {
    const int bx = 7, bw = w - 14, by = h - 5;
    wgt.drawFastHLine(bx, by, bw, C_EDGE);
    wgt.drawFastHLine(bx, by + 1, bw, C_EDGE);
    int fw = (int)(bw * bar);
    if (fw < 2) fw = 2;
    wgt.fillRect(bx, by, fw, 2, C_METER);
    wgt.fillRect(bx + bw - 2, by - 2, 2, 6, C_GOLD);
  }
  wEnd(x, y);
  done(id, k);
}

// Centred card: LABEL / value / caption.
static void drawStatCard(int id, int x, int y, int w, int h, const char *label, const char *value,
                         const char *cap, bool known)
{
  char k[96];
  snprintf(k, sizeof(k), "sc|%s|%s|%s|%d|%d", label, value, cap, known, w);
  if (!need(id, k))
    return;
  if (!wBegin(w, h, C_BG))
    return;
  panel(wgt, 0, 0, w, h, 6, C_CARD, C_EDGE, C_BG);
  const bool P = isPortrait();
  text(wgt, label, w / 2, 3, 9, C_DIM, C_CARD, Align::TopCenter);
  unsigned vs = P ? 16 : 15;
  while (vs > 11 && textW(value, vs) > w - 10)
    vs--;
  text(wgt, known ? value : "--", w / 2, P ? 14 : 13, vs, known ? C_TEXT : C_DIM, C_CARD, Align::TopCenter);
  caption(wgt, cap, w / 2, h - 12, w - 6, Align::TopCenter, C_CARD);
  wEnd(x, y);
  done(id, k);
}


// Pool link in plain words.
static void poolState(String &v, uint16_t &col)
{
  char perr[48];
  getPoolError(perr, sizeof(perr));
  if (WiFi.status() != WL_CONNECTED) { v = "NO WI-FI"; col = C_BAD; }
  else if (poolAuthorized() == 0) { v = "REFUSED"; col = C_BAD; } // wallet refused (upstream #11): shares would all fail
  else if (uiStatus() == NM_hashing) { v = "ONLINE"; col = C_GOOD; }
  else if (perr[0]) { v = "REFUSED"; col = C_BAD; }
  else { v = "LINKING"; col = C_WARN; }
}

// "~73 min": how often a proof (share) should arrive at this speed
static String fmtEvery(double poolDiff, float kh)
{
  if (!(kh > 0) || !(poolDiff > 0)) return "--";
  double sec = poolDiff * 4294967296.0 / (kh * 1000.0);
  char b[24];
  if (sec >= 5400) snprintf(b, sizeof(b), "~%.1f h", sec / 3600.0);
  else if (sec >= 90) snprintf(b, sizeof(b), "~%.0f min", sec / 60.0);
  else snprintf(b, sizeof(b), "~%.0f s", sec);
  return String(b);
}

// Everyone's guesses per second, from the live job's difficulty (per coin).
static double worldHs()
{
  return g_networkDifficulty > 0 ? g_networkDifficulty * 4294967296.0 / (double)blockTargetSecs() : 0;
}

static String uptimeNow()
{
  return fmtUptime(String((unsigned long)(upTime / 86400)) + " " + String((unsigned long)((upTime / 3600) % 24)) + ":" +
                   String((unsigned long)((upTime / 60) % 60)) + ":" + String((unsigned long)(upTime % 60)));
}

// Compact difficulty: 0.00015, 0.84, 3.21, 31.1, 412, 1.8K, 140.6T
static void fmtDiff(double v, char *b, size_t n)
{
  static const char *suf[] = {"", "K", "M", "B", "T", "P", "E"};
  if (!(v > 0)) { snprintf(b, n, "0"); return; }
  if (v < 1) { snprintf(b, n, "%.3g", v); return; }
  int i = 0;
  while (v >= 1000.0 && i < 6) { v /= 1000.0; i++; }
  if (i == 0)
    snprintf(b, n, v >= 100 ? "%.0f" : "%.3g", v);
  else
    snprintf(b, n, v >= 100 ? "%.0f%s" : "%.1f%s", v, suf[i]);
}

static void fmtAge(uint32_t now, uint32_t t, char *b, size_t n)
{
  if (!now || !t || t > now + 60) { snprintf(b, n, "--"); return; }
  uint32_t s = now > t ? now - t : 0;
  if (s < 60) snprintf(b, n, "now");
  else if (s < 3600) snprintf(b, n, "%um", (unsigned)(s / 60));
  else if (s < 86400) snprintf(b, n, "%uh", (unsigned)(s / 3600));
  else snprintf(b, n, "%ud", (unsigned)(s / 86400));
}

// Where a difficulty sits between the pool floor (0) and a block (1), log scale.
static float ladderFrac(double v, double lo, double hi)
{
  if (!(v > 0) || hi - lo < 0.1) return 0;
  double f = (log10(v) - lo) / (hi - lo);
  return f < 0 ? 0 : (f > 1 ? 1 : (float)f);
}

// thin "how high on the ladder" bar with a trophy-coloured end cap
static void ladderBar(TFT_eSPI &d, int x, int y, int w, int h, float f, uint16_t col)
{
  d.fillRoundRect(x, y, w, h, h / 2, C_EDGE);
  int fw = (int)(w * f);
  if (fw < h) fw = h;
  d.fillRoundRect(x, y, fw, h, h / 2, col);
  d.fillRect(x + w - 2, y - 2, 2, h + 4, C_GOLD);
}

// ============================================================ MINE screen ==
// Dial = guesses per second; inner thin ring = tries this network round
// (drains at every new block); the last minute of speed; proofs; pool link.
//   Portrait : dial cy=136 r=98, chart 6,208 228x74, strip y=285
//   Landscape: dial cx=100 cy=116 r=86, chart 196,30 116x160, strip y=202

struct MineV
{
  HdrV hdr;
  String hash, okBad, jobLabel, job, every;
  String rA, rB, rC; // small round lines (above / below the hero)
  String bestHex;    // first 20 hex digits of the best hash this round ("" = none yet)
  int winZ = 0;      // leading hex zeros of the last winning block hash
  String guesses;    // guesses this round (resets at a new block)
  uint16_t rACol = 0, rBCol = 0;
  uint16_t jobCol = 0, jobICol = 0, jobIcon = 0, okCol = 0;
  float kh = 0;
  bool flash = false;

  // Odds / Multifunctional Shares / Race additions
  double netDiffRaw = 0;
  double bestDiffRaw = 0;
  double poolDiff = 1;
  uint32_t nowUtc = 0;
  uint32_t seq = 0;
  uint32_t blockSec = 0; // since network's last block
  String tries;          // your guesses since then
  char coin[8] = "BTC";
  int nShares = 0;
  ShareRec shares[SHARE_HIST_N];
};

// Panels under the half-circle dial.
//   Portrait : one box 6,122 228x196:
//              top: Closest Try & Guesses (y=124..160, h=36)
//              spd: 5m Speed Microchart (y=163..215, h=52)
//              shares: Multifunctional Shares Ladder (y=218..316, h=98)
//   Landscape: under the dial (4,122 200x116) has 5m microchart over shares ladder,
//              right column 208,26 108x212 has closest try over guesses over race
static Rect mineChartRect() { return isPortrait() ? Rect{6, 96, 228, 222} : Rect{4, 122, 200, 116}; }
static Rect mineChart2Rect() { return isPortrait() ? Rect{0, 0, 0, 0} : Rect{208, 26, 108, 212}; }
struct MinePanelG
{
  Rect top;    // Closest Try (and Guesses in portrait)
  Rect spd;    // 5m Speed Microchart
  Rect shares; // Multifunctional Shares Ladder
  Rect gss;    // Guesses (landscape right column)
  Rect race;   // Last Block race (landscape right column)
  int sep1Y, sep2Y; // separators in panel 1
  int divX;         // vertical divider in portrait row 1
  int sepCol1Y, sepCol2Y; // separators in landscape right column
};
static MinePanelG minePanelG()
{
  if (isPortrait())
    return {
        Rect{0, 0, 0, 0},       // top: Closest Try + Guesses removed per user request
        Rect{0, 0, 0, 0},       // spd: removed (5m speed microchart removed per user request)
        Rect{8, 96, 224, 222}, // shares: RECENT ATTEMPTS (conveyor strip sits above, y 88..120)
        Rect{0, 0, 0, 0},
        Rect{0, 0, 0, 0},
        -1, -1, -1,            // sep1Y, sep2Y, divX (none)
        -1, -1
    };
  return {
      Rect{0, 0, 0, 0},         // top: Closest Try removed per user request
      Rect{6, 124, 196, 52},    // spd: 5m Microchart under dial
      Rect{6, 180, 196, 56},    // shares: Shares Ladder under microchart
      Rect{0, 0, 0, 0},         // gss: Guesses removed per user request
      Rect{210, 30, 104, 206},  // race: Last Block race fills the right column
      178, -1, -1,              // sep1Y, sep2Y, divX
      -1, -1                    // sepCol1Y, sepCol2Y (none)
  };
}

static void chromeMine(TFT_eSPI &d)
{
  if (!shotOn)
    memset(segLvl, 0xFF, sizeof(segLvl)), memset(rndLvl, 0xFF, sizeof(rndLvl)), memset(hexShown, 0, sizeof(hexShown)), jobRingInvalidate();
  gaugeDraw(d, gaugeShown);
  roundRingDraw(d, roundShown, winnerZeros());
  const Rect c = mineChartRect();
  const MinePanelG g = minePanelG();
  if (!isPortrait()) // portrait unified screen is frameless (ribbon has its own frame)
    panel(d, c.x, c.y, c.w, c.h, 6, C_BG, C_EDGE, C_BG); // black inside, thin gray border
  const Rect c2 = mineChart2Rect();
  if (c2.w > 0) panel(d, c2.x, c2.y, c2.w, c2.h, 6, C_BG, C_EDGE, C_BG);
  if (g.sep1Y > 0) d.drawFastHLine(c.x + 6, dY(g.sep1Y), c.w - 12, C_EDGE);
  if (g.sep2Y > 0) d.drawFastHLine(c.x + 6, dY(g.sep2Y), c.w - 12, C_EDGE);
  if (g.divX > 0) d.drawFastVLine(g.divX, dY(g.top.y + 3), g.top.h - 6, C_EDGE);
  if (g.sepCol1Y > 0) d.drawFastHLine(c2.x + 6, dY(g.sepCol1Y), c2.w - 12, C_EDGE);
  if (g.sepCol2Y > 0) d.drawFastHLine(c2.x + 6, dY(g.sepCol2Y), c2.w - 12, C_EDGE);
}

// ---- data, sampled once a second on any screen (display task, no I/O) ----
// Speed: 60 x 1 s samples (0.1 KH/s units) from the miner's KH counter.
// Records: the last 3 times my best leading-zero count this round went UP.
#define HR_N 300 // 5 minutes of ~1 Hz speed samples (0.1 KH/s each)
#define HR_RM 8   // chart line: rolling mean over the last 8 samples (~8 s)
static uint16_t hrS[HR_N];
static uint16_t hrHead = 0, hrCount = 0;
// i-th newest sample (0 = newest); i < hrCount
static inline uint16_t hrBack(int i) { return hrS[(hrHead + HR_N - 1 - i) % HR_N]; }
// Held average of the window (0.1 KH/s; 0 = none yet): the panel's header and
// dashed line. Taken once 10 samples exist, then refreshed every 60 samples so
// it settles instead of jittering. Also the reference for the outlier filter.
static float hrAvgHeld = 0.0f;
static uint32_t hrAvgAt = 0; // hrEpoch when it was taken
static uint32_t hrEpoch = 0;
#define REC_N 3
static uint32_t recT[REC_N];
static uint8_t recZ[REC_N];
static uint8_t recHead = 0, recCount = 0;
static int recBest = 0;      // best zeros seen this round (0 = none yet)
static uint32_t recEpoch = 0; // bumps on a new record or a new round
static int bestZerosNow()
{
  uint8_t bh[32];
  if (!getRoundBestHash(bh)) return 0;
  int z = 0;
  for (int i = 0; i < 32; i++)
  {
    if (bh[i] == 0) { z += 2; continue; }
    if (bh[i] < 0x10) z++;
    break;
  }
  return z;
}
static void panelSample()
{
  static uint32_t lastMs = 0, lastKh = 0, lastBlk = 0;
  const uint32_t now = millis();
  // speed: one sample per miner stats tick (about 1 Hz), timed with the tick's
  // own timestamp, not when this loop happens to notice it (that lag made
  // +/-50% spikes)
  const uint32_t s1 = g_khTickSeq;
  const uint32_t kh = g_khTickKh, tickMs = g_khTickMs;
  if (!(s1 & 1) && s1 == g_khTickSeq && kh != lastKh)
  {
    const uint32_t dt = tickMs - lastMs;
    // The first few ticks after boot, and while the miner is reconnecting /
    // has no job (plus a few ticks after it resumes), are not a real rate.
    static uint8_t warm = 0, odd = 0;
    uint32_t v = (lastMs && kh > lastKh && dt >= 500UL && dt <= 5000UL)
                     ? (uint32_t)(((uint64_t)(kh - lastKh) * 10000ULL) / dt) // 0.1 KH/s
                     : 0;
    if (!getMinerStatus().subscribed || lastJobAgeSec() < 0) { warm = 0; v = 0; }
    if (v && warm < 8) { warm++; v = 0; }
    // one-off outliers (> 2x or < 0.5x the held average) would stretch the
    // 5 min band; skip them, but accept after 10 in a row (a real change)
    if (v && hrAvgHeld > 0.0f && (v > 2.0f * hrAvgHeld || v < 0.5f * hrAvgHeld))
    {
      if (++odd < 10) v = 0;
      else { odd = 0; hrAvgHeld = 0.0f; } // re-take the average from new samples
    }
    else if (v) odd = 0;
    if (v >= 1000) // 100 KH/s floor
    {
      hrS[hrHead] = v > 65535 ? 65535 : (uint16_t)v;
      hrHead = (hrHead + 1) % HR_N;
      if (hrCount < HR_N) hrCount++;
      hrEpoch++;
      if (hrAvgHeld <= 0.0f ? hrCount >= 10 : hrEpoch - hrAvgAt >= 60)
      {
        uint32_t sum = 0;
        for (int i = 0; i < hrCount; i++) sum += hrS[i];
        hrAvgHeld = (float)sum / hrCount;
        hrAvgAt = hrEpoch;
      }
    }
    lastKh = kh;
    lastMs = tickMs;
  }
  // a new block (the prev-block hash changed): the round starts over
  const uint32_t nb = g_newBlockMs;
  if (nb != lastBlk)
  {
    lastBlk = nb;
    recCount = 0;
    recHead = 0;
    recBest = 0;
    recEpoch++;
  }
  const int z = bestZerosNow();
  if (z > recBest)
  { // strictly better than this round's best so far: a record
    recBest = z;
    recT[recHead] = now;
    recZ[recHead] = (uint8_t)z;
    recHead = (recHead + 1) % REC_N;
    if (recCount < REC_N) recCount++;
    recEpoch++;
  }
}

// Guesses this round / what a typical block (blockTargetSecs) takes at the average
// speed (last 60 s; the dial reading until samples exist). 1.0 = one block's worth.
static float roundRatio(float khFallback)
{
  uint32_t sum = 0; // last 60 s only (the history buffer holds 5 min)
  const int n60 = hrCount < 60 ? hrCount : 60;
  for (int i = 0; i < n60; i++) sum += hrBack(i);
  const float kh = n60 ? (float)sum / n60 / 10.0f : khFallback;
  if (!(kh > 1.0f)) return 0.0f;
  return (float)((double)g_currentBlockHashes / ((double)kh * 1000.0 * (double)blockTargetSecs()));
}
static float roundFill(float khFallback)
{
  const float r = roundRatio(khFallback);
  return r >= 1.0f ? (float)HEX_N : r * HEX_N;
}

static void fmtAge(uint32_t s, char *b, size_t n)
{
  if (s < 3) snprintf(b, n, "now");
  else if (s < 60) snprintf(b, n, "%lus", (unsigned long)s);
  else if (s < 3600) snprintf(b, n, "%lum", (unsigned long)(s / 60));
  else snprintf(b, n, "%luh", (unsigned long)(s / 3600));
}

// The panel's header row also carries the round news, so no strip under
// the dial is kept empty for it: normally "5m AVG 982 KH/s" (+ "1.4x AVG
// ROUND" on the right in a long round); for 5 s after a network block it
// shows "NEW #N" (green) and "ZEROS RESET".
static void drawSpeedPanel(const Rect &r, float khNow, const String &news, uint16_t newsCol,
                           const String &note, uint16_t noteCol)
{
  const bool P = isPortrait() || r.w > 150; // wide box: one-line header
  (void)khNow;
  char k[96];
  snprintf(k, sizeof(k), "s|%lu|%d|%s|%s", (unsigned long)hrEpoch, P ? 1 : 0, news.c_str(), note.c_str());
  if (!need(W_CHART, k))
    return;
  const float avgHeld = hrAvgHeld; // held in panelSample()
  const bool haveAvg = avgHeld > 0.0f;
  // Fixed band: anchor +/-15%. The anchor is the held average and only
  // re-centers when that average drifts more than 5% from it, so the top and
  // bottom stay put and the line moves inside them. Samples outside the band
  // are clipped to the edge and marked with a caret there (spikes stay
  // visible but never stretch the scale). Units: 0.1 KH/s.
  static float anchor = 0.0f;
  float anc = anchor;
  if (haveAvg)
  {
    if (anchor <= 0.0f || fabsf(avgHeld - anchor) > 0.05f * anchor) anchor = avgHeld;
    anc = anchor;
  }
  else if (hrCount)
  { // before the first held average: centre on what we have (not stored)
    uint32_t sum = 0;
    for (int i = 0; i < hrCount; i++) sum += hrS[i];
    anc = (float)sum / hrCount;
  }
  const int hi = (int)lroundf(anc * 1.15f), lo = (int)lroundf(anc * 0.85f);
  const int x0 = r.x + 4, x1 = r.x + r.w - 5;
  const int pTop = r.y + 17, pBot = r.y + r.h - 5; // microchart band (header row above)
  const int mid = (pTop + pBot) / 2;
  banded(r.x, r.y, r.w, r.h, C_BG, [&] {
    TFT_eSPI &d = out();
    d.fillRect(r.x, dY(r.y), r.w, r.h, C_BG);
    char t[24];
    if (news.length())
    { // a network block just landed: the header row becomes the news
      unsigned ns = 14;
      const int nw = (x1 - x0) - textW("ZEROS RESET", 10) - 8;
      while (ns > 10 && textW(news.c_str(), ns) + 1 > nw) ns--;
      text(d, news.c_str(), x0, dY(r.y), ns, newsCol, C_BG);
      text(d, news.c_str(), x0 + 1, dY(r.y), ns, newsCol, C_BG); // bolder stroke
      text(d, "ZEROS RESET", x1, dY(r.y + 2), 10, C_TEXT, C_BG, Align::TopRight);
    }
    else
    {
      const char *lbl = "5m AVG"; // the held average; the dial already shows the live number
      text(d, lbl, x0, dY(r.y + 2), 10, C_DIM, C_BG);
      if (haveAvg) snprintf(t, sizeof(t), "%d KH/s", (int)(avgHeld / 10.0f + 0.5f));
      else snprintf(t, sizeof(t), "-- KH/s");
      text(d, t, x0 + 44, dY(r.y), 13, C_METER, C_BG);
      if (note.length())
      {
        unsigned ts = 10;
        const int room = (x1 - x0) - (44 + textW(t, 13) + 8);
        while (ts > 8 && textW(note.c_str(), ts) > room) ts--;
        text(d, note.c_str(), x1, dY(r.y + 2), ts, noteCol, C_BG, Align::TopRight);
      }
    }
    // thin rule under the header row, like the panel's other separators
    d.drawFastHLine(x0 + 2, dY(r.y + 15), x1 - x0 - 4, mix565(C_BG, C_EDGE, 160));
    const uint16_t guide = mix565(C_BG, C_EDGE, 200);
    if (hrCount < 2)
    {
      for (int x = x0; x <= x1; x += 4)
      {
        d.drawPixel(x, dY(pTop), guide);
        d.drawPixel(x, dY(pBot), guide);
      }
      caption(d, "collecting...", x0, dY(mid - 5), x1 - x0, Align::TopLeft, C_BG);
      return;
    }
    // right gutter: the band's real top / bottom in KH/s
    const int gx1 = x1 - (P ? 24 : 22); // plot's right edge
    char tl[8];
    snprintf(tl, sizeof(tl), "%d", (int)lroundf(anc * 0.115f)); // KH/s
    text(d, tl, x1, dY(pTop - 4), 10, C_DIM, C_BG, Align::TopRight);
    snprintf(tl, sizeof(tl), "%d", (int)lroundf(anc * 0.085f));
    text(d, tl, x1, dY(pBot - 5), 10, C_DIM, C_BG, Align::TopRight);
    for (int x = x0; x <= gx1; x += 4) // faint top / bottom guides
    {
      d.drawPixel(x, dY(pTop), guide);
      d.drawPixel(x, dY(pBot), guide);
    }
    const int bandH = pBot - pTop;
    auto Y = [&](float v) {
      int y = pBot - (int)lroundf((v - lo) * bandH / (float)(hi - lo));
      if (y < pTop) y = pTop;
      if (y > pBot) y = pBot;
      return y;
    };
    // fixed 5 min axis, oldest .. newest; a short history grows from the right
    const int n = hrCount, span = HR_N - 1, w = gx1 - x0;
    auto X = [&](int i) { return gx1 - (int)((long)(n - 1 - i) * w / span); };
    // The line is a trailing rolling mean of the last HR_RM samples (~8 s):
    // calm enough that one slow / fast second doesn't spike it, short enough
    // that a real change shows within a few seconds. Oldest .. newest.
    static uint16_t sm[HR_N];
    {
      uint32_t run = 0;
      for (int i = 0; i < n; i++)
      {
        run += hrS[(hrHead + HR_N - n + i) % HR_N];
        if (i >= HR_RM) run -= hrS[(hrHead + HR_N - n + i - HR_RM) % HR_N];
        const int cnt = i + 1 < HR_RM ? i + 1 : HR_RM;
        sm[i] = (uint16_t)((run + cnt / 2) / cnt);
      }
    }
    // soft area under the line: per pixel column, down from its highest sample
    const uint16_t fill = mix565(C_BG, C_METER, 55);
    int cx = -1, cy = pBot;
    for (int i = 0; i < n; i++)
    {
      const int x = X(i), y = Y(sm[i]);
      if (x != cx)
      {
        if (cx >= 0 && cy < pBot) d.drawFastVLine(cx, dY(cy), pBot - cy, fill);
        cx = x;
        cy = y;
      }
      else if (y < cy) cy = y;
    }
    if (cx >= 0 && cy < pBot) d.drawFastVLine(cx, dY(cy), pBot - cy, fill);
    int px = -1, py = 0, lastCx = -99;
    for (int i = 0; i < n; i++)
    {
      const uint16_t v = sm[i];
      const int x = X(i), y = Y(v);
      if (px >= 0) d.drawLine(px, dY(py), x, dY(y), C_METER);
      if ((v > hi || v < lo) && x - lastCx >= 3) // clipped: caret at that edge
      {
        if (v > hi) d.fillTriangle(x - 2, dY(pTop + 3), x + 2, dY(pTop + 3), x, dY(pTop - 1), C_TEXT);
        else d.fillTriangle(x - 2, dY(pBot - 3), x + 2, dY(pBot - 3), x, dY(pBot + 1), C_TEXT);
        lastCx = x;
      }
      px = x;
      py = y;
    }
    d.fillCircle(px, dY(py), 2, C_METER); // now (tip of the rolling mean)
    text(d, "now", gx1, dY(pBot - 6), 10, C_METER, C_BG, Align::TopRight);
  });
  done(W_CHART, k);
}

static void diamond(TFT_eSPI &d, int x, int y, int s, uint16_t c)
{
  d.fillTriangle(x - s, dY(y), x + s, dY(y), x, dY(y - s), c);
  d.fillTriangle(x - s, dY(y), x + s, dY(y), x, dY(y + s), c);
}

// Closest try + guesses this round
static void drawClosestTry(const Rect &r, const MineV &m)
{
  const bool P = isPortrait();
  const bool netKnown = m.netDiffRaw > 0;
  const double net = netKnown ? m.netDiffRaw : 1e6;
  double best = m.bestDiffRaw;
  for (int i = 0; i < m.nShares; i++)
    if (m.shares[i].diff > best) best = m.shares[i].diff;

  char bestS[16], netS[16], needS[16];
  fmtDiff(best, bestS, sizeof(bestS));
  if (netKnown) fmtDiff(net, netS, sizeof(netS));
  else snprintf(netS, sizeof(netS), "--");
  const bool haveBest = best > 0 && netKnown;
  fmtDiff(haveBest ? net / best : 0, needS, sizeof(needS));

  const double poolFloor = m.poolDiff > 0 ? m.poolDiff : 1.0;
  double floorD = poolFloor;
  for (int i = 0; i < m.nShares; i++)
    if (m.shares[i].diff > 0 && m.shares[i].diff < floorD) floorD = m.shares[i].diff;
  const double lo = log10(floorD);
  const double hi = log10(net > floorD ? net : floorD * 10.0);

  char k[128];
  snprintf(k, sizeof(k), "ct|%s|%s|%s|%s|%s|%d", bestS, netS, needS, m.guesses.c_str(), m.rA.c_str(), P ? 1 : 0);
  if (!need(W_ARCH_TOP, k))
    return;

  banded(r.x, r.y, r.w, r.h, C_BG, [&] {
    TFT_eSPI &d = out();
    d.fillRect(r.x, dY(r.y), r.w, r.h, C_BG);
    const int x0 = r.x + 4;
    const int y0 = r.y;

    if (P)
    {
      // Left 65% (x=8..150): Closest Try (or network block toast)
      if (m.rA.length())
      {
        text(d, m.rA.c_str(), x0, dY(y0 + 2), 12, m.rACol, C_BG);
        text(d, m.rB.c_str(), 148, dY(y0 + 2), 10, m.rBCol, C_BG, Align::TopRight);
      }
      else
      {
        text(d, "CLOSEST TRY", x0, dY(y0 + 2), 10, C_DIM, C_BG);
        if (haveBest)
        {
          char l1[24];
          if (best >= net) snprintf(l1, sizeof(l1), "TARGET MET");
          else snprintf(l1, sizeof(l1), "1 in %s", needS);
          text(d, l1, 148, dY(y0 + 2), 10, best >= net ? C_GOLD : C_TEXT, C_BG, Align::TopRight);
        }
        else
        {
          text(d, "no shares", 148, dY(y0 + 2), 10, C_DIM, C_BG, Align::TopRight);
        }
      }

      // Row 2: score + need
      const unsigned vs = 17;
      text(d, best > 0 ? bestS : "--", x0, dY(y0 + 15), vs, C_BEST, C_BG);
      if (netKnown)
      {
        char of[24];
        if (best >= net) snprintf(of, sizeof(of), "target %s", netS);
        else snprintf(of, sizeof(of), "need %s", netS);
        int ox = x0 + textW(best > 0 ? bestS : "--", vs) + 6;
        text(d, of, ox, dY(y0 + 19), 10, C_DIM, C_BG);
      }

      // Row 3: wide sleek progress bar
      ladderBar(d, x0, y0 + 35, 148 - x0, 4, haveBest ? ladderFrac(best, lo, hi) : 0, C_BEST);

      // Right 35% (x=156..230): Guesses this round in C_GUESS blue
      const int cxG = 193;
      text(d, m.guesses.c_str(), cxG, dY(y0 + 5), 18, C_GUESS, C_BG, Align::TopCenter);
      text(d, "GUESSES", cxG, dY(y0 + 25), 10, C_DIM, C_BG, Align::TopCenter);
    }
    else
    {
      // Landscape: right column card (w=104, h=58)
      text(d, "CLOSEST TRY", x0, dY(y0 + 2), 10, C_DIM, C_BG);
      const unsigned vs = 17;
      text(d, best > 0 ? bestS : "--", x0, dY(y0 + 13), vs, C_BEST, C_BG);
      if (haveBest)
      {
        char l1[24];
        if (best >= net) snprintf(l1, sizeof(l1), "TARGET MET");
        else snprintf(l1, sizeof(l1), "1 in %s", needS);
        text(d, l1, r.x + r.w - 4, dY(y0 + 15), 10, best >= net ? C_GOLD : C_TEXT, C_BG, Align::TopRight);
      }
      if (netKnown)
      {
        char of[24];
        if (best >= net) snprintf(of, sizeof(of), "target %s", netS);
        else snprintf(of, sizeof(of), "need %s", netS);
        text(d, of, x0, dY(y0 + 33), 10, C_DIM, C_BG);
      }
      ladderBar(d, x0, y0 + 47, r.w - 8, 4, haveBest ? ladderFrac(best, lo, hi) : 0, C_BEST);
    }
  });
  done(W_ARCH_TOP, k);
}

// Multifunctional Shares Figure: 6 signals in one module
// 1. Share difficulty (dot height on log10 ladder)
// 2. Best share (magenta circle + outer ring)
// 3. Leading-zero records (magenta diamonds on the ladder rail)
// 4. Block target (gold NEED line + trophy icon)
// 5. Share count & cadence (caption)
// 6. Block odds (caption)
// RECENT ATTEMPTS: three lanes MISS | SHARE | BLOCK, time falls down (NOW at top).
//  MISS  = real sampled attempts below the pool share target (mining.h sampler:
//          uniform SW tap = dim dots, 16-bit prefilter near-misses = bright).
//          x = log difficulty from the smallest possible (2^-32) to pool diff.
//  SHARE = actual shares the pool answered (share log); hollow = pool refused.
//          x = log(diff/pool) up to the network target.
//  BLOCK = share-log hashes >= network target; x = log(diff/net) over 16x.
// Bins: MISS = attempts since boot - shares found; SHARE = shares found
// (accepted shown when different); BLOCK = valid blocks.
// Redraw budget for RECENT ATTEMPTS (checked by scripts/check_mining_starvation.py).
// Redrawing this figure too often starves the stratum/job feed and the miner
// (measured: ~5 redraws/s dropped ~1000 KH/s to ~690). Do not lower these.
#define ATT_DOTS_MIN_MS 1000     // dot layer (text-free): at most once per second
#define ATT_MISS_BIN_MIN_MS 5000 // MISS bin counter: at most every 5 s
#define ATT_WIN_SEC 60 // fixed time window (the 15s/30s/60s tabs were removed)
// Screen 0 (A) spectrogram: 28 rows of ~2.14 s (square cells), anchored to
// absolute time (row = nowMs / ATT_ROW_MS), so between scrolls only the newest
// row changes and only it is repainted; the whole body only on a scroll.
// Keep ATT_ROW_MS >= 2000 (starvation guard): more rows = more full repaints.
#define ATT_ROWS 28
#define ATT_ROW_MS (ATT_WIN_SEC * 1000 / ATT_ROWS) // 2142
// Mine chart modes (tap the chart / band to cycle 0 -> 1 -> 0):
//  0 = Living Histogram (rain piles + live cap pulse & sparks)
//  1 = Hunt & Chase (60s max-bits radar sweep + near-miss waterfall)
#define MINE_CHART_N 2
static uint8_t g_mineChartMode = 0;
static volatile int8_t g_mineChartReq = -1; // web request, applied by the display task
#define HUNT_SWEEP_H 54   // View 1 top strip: 60s per-second max-bits radar sweep
#define HUNT_ROW_MS  1500 // View 1 waterfall row duration (15 rows ~= 22.5s)
#define ATT_LABEL_H  10   // 0 / 16 / share / NET axis labels at bottom of View 1
// ---- Screen 1 rain piles: session counts per leading-zero bit ----
// Fed ONLY from the display/monitor task (rainTick, at most every RAIN_TICK_MS)
// out of the existing TAP sample ring and share log: nothing new on any mining
// path. Counts are kept per bit (bits = 32 + log2(diff), in fixed sub-bit
// bins), NOT per chart column: the 16 MISS / SHARE / BLOCK columns are mapped
// at draw time from the live pool / network targets (same mapping as
// Screen 0), so a pool switch (BTC Tb 32 <-> Shears Tb ~23) never mixes bins.
// Pile height doubles per row: h = 1 + 27 * log2(hashes) / 40.
#define RAIN_TICK_MS 1000
#define RAIN_FULL_LOG2 40 // pile full scale: 2^40 hashes (~13 days at 1 MH/s); full = white cap
// Half-bit bins (a MISS column is Tb / 16 = 1.4 .. 2 bits wide). Kept small:
// the heap is tight (a web screenshot needs a ~10 KB block on top of WiFi).
#define RAIN_TAP_PER_BIT 2   // TAP samples: half-bit bins
#define RAIN_TAP_BINS 96     //  0 .. 48 bits (a 2^16-diff hash; higher clamps to the last bin)
#define RAIN_SHR_PER_BIT 2   // shares / blocks: half-bit bins
#define RAIN_SHR_BINS 224    //  0 .. 112 bits (BTC block ~79)
struct RainPiles
{
  uint32_t ver;
  uint32_t tap[RAIN_TAP_BINS];  // TAP samples per half-bit bin (<16 bits scaled by hashes/taps)
  uint32_t cand[CAND_BIN_COUNT]; // unsampled 16-bit prefilter candidates (16..48 bits, half-bit bins)
  uint16_t shr[RAIN_SHR_BINS];  // shares (incl. blocks) per bit bin, from the share log (saturating)
  double hashes;     // hashes mined while counting (MISS <16b hashes = cnt * hashes / taps)
  uint32_t taps;     // TAP samples counted
  uint32_t shareUtc; // newest share already counted (share log dedupe)
  uint32_t crc;
};
static RainPiles g_rain;
// Session-only share/block bins for the unified portrait screen, so its SHR and
// BLK lanes agree with the session counters in the footer. The persisted piles
// above keep their history.
static uint16_t s_sessionShr[RAIN_SHR_BINS];
static bool s_rainInit = false;
static uint32_t s_rainSampSeq = 0, s_rainShareSeq = 0, s_rainLastMs = 0;
static uint64_t s_rainLastHashes = 0;
static uint32_t s_rainLastCand[CAND_BIN_COUNT];
static volatile bool g_rainResetReq = false; // web reset-session -> applied by rainTick
static HashSampleRec s_sampBuf[HASH_SAMP_N]; // display task only (figure + rainTick, under g_displayMutex)
static CandSampleRec s_candBuf[CAND_RING_N]; // display task only (View 1 waterfall, under g_displayMutex)
static uint32_t s_colPulseMs[48];            // last live hit timestamp per column (View 0 cap flare)
static int8_t s_rainPend = -1;      // column of the newest landing (next drop to show)
static bool s_rainPendShare = false; // pending drop is a share / block (wins over samples)
#define RAIN_DROP_STEP 7             // rows a drop falls per dots tick (4 ticks top to bottom)
void cydRainReset() { g_rainResetReq = true; }

// Persistence (Preferences, from rainTick on the display/monitor task only):
// the piles at most every RAIN_SAVE_MS and only if they changed; the chart
// view once it has stayed put for CHART_SAVE_DEBOUNCE_MS (not on every tap).
#define RAIN_SAVE_MS 600000          // 10 min
#define CHART_SAVE_DEBOUNCE_MS 10000 // view must be stable this long before it is saved
#define RAIN_PREFS_NS "cyd_rain"
#define RAIN_VER 0x34494152u         // "RAI4": adds unsampled 16..48b candidate bins (older blobs discarded)
static uint32_t rainCrc(const RainPiles &r)
{
  // FNV-1a over everything before the crc field
  const uint8_t *b = (const uint8_t *)&r;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < offsetof(RainPiles, crc); i++) h = (h ^ b[i]) * 16777619u;
  return h;
}
static void rainLoad()
{
  Preferences p;
  memset(&g_rain, 0, sizeof(g_rain));
  if (!p.begin(RAIN_PREFS_NS, true))
    return;
  static RainPiles r; // ~1.7 KB: off the caller stack
  const size_t n = p.getBytes("p1", &r, sizeof(r));
  p.end();
  if (n == sizeof(r) && r.ver == RAIN_VER && r.crc == rainCrc(r))
    g_rain = r;
  else if (n)
    Serial.println("[CYD] rain piles: saved blob rejected (size/version/checksum)");
}
static void rainSave()
{
  g_rain.ver = RAIN_VER;
  g_rain.crc = rainCrc(g_rain);
  Preferences p;
  if (p.begin(RAIN_PREFS_NS, false))
  {
    p.putBytes("p1", &g_rain, sizeof(g_rain));
    p.end();
  }
}
static void rainErase()
{
  Preferences p;
  if (p.begin(RAIN_PREFS_NS, false))
  {
    p.remove("p1");
    p.end();
  }
}
static int s_chartSaved = -1; // view stored in cyd_ui/"chart"
static void chartModeSave(int mode)
{
  Preferences p;
  if (p.begin("cyd_ui", false))
  {
    p.putUChar("chart", (uint8_t)mode);
    p.end();
  }
  s_chartSaved = mode;
}

// Bit bin <-> chart column mapping (draw time and the drop sprite).
static int rainBin(double bits, int perBit, int nBins)
{
  int q = (int)floor(bits * perBit);
  return q < 0 ? 0 : (q >= nBins ? nBins - 1 : q);
}
static int rainClampCol(int k) { return k < 0 ? 0 : (k > 15 ? 15 : k); }
static double rainMissW(double Tb) { return Tb > 0 ? Tb / 16.0 : 1.0; }
static int rainMissCol(double bits, double Tb) { return rainClampCol((int)floor(bits / rainMissW(Tb))); }
// SHARE: (Nb - Tb) / 16 bits per column from Tb; BLOCK: one bit per column from Nb.
// Anything below the live share target stays in MISS (the share log also holds
// results from an easier pool difficulty).
static int rainShareCol(double bits, double Tb, double Nb, bool netKnown)
{
  if (bits < Tb) return rainMissCol(bits, Tb);
  if (netKnown && bits >= Nb) return 32 + rainClampCol((int)floor(bits - Nb));
  const double shareW = (netKnown && Nb > Tb) ? (Nb - Tb) / 16.0 : 1.0;
  return 16 + rainClampCol((int)floor((bits - Tb) / shareW));
}
// The 48 column counts for the live targets on one unified full-miner scale:
//  * MISS < 16 bits: uniform TAP samples scaled by hashes / taps
//  * MISS 16 .. Tb : unsampled 16-bit prefilter candidates (direct counts)
//  * SHARE / BLOCK : unsampled share log (direct counts)
static void rainColumns(double Tb, double Nb, bool netKnown, float col[48])
{
  for (int k = 0; k < 48; k++) col[k] = 0;
  const double sc = g_rain.taps ? g_rain.hashes / (double)g_rain.taps : 0.0;
  for (int q = 0; q < RAIN_TAP_BINS; q++)
  {
    if (!g_rain.tap[q]) continue;
    const double b = (q + 0.5) / RAIN_TAP_PER_BIT;
    if (b >= (double)CAND_BIN_MIN_BIT || b >= Tb) continue; // >=16b comes from unsampled candidates
    col[rainMissCol(b, Tb)] += (float)((double)g_rain.tap[q] * sc);
  }
  for (int c = 0; c < CAND_BIN_COUNT; c++)
  {
    if (!g_rain.cand[c]) continue;
    const double b = (double)CAND_BIN_MIN_BIT + (c + 0.5) / CAND_BIN_PER_BIT;
    if (b >= Tb) continue; // at / above the share target: counted in SHARE
    col[rainMissCol(b, Tb)] += (float)g_rain.cand[c];
  }
  for (int h = 0; h < RAIN_SHR_BINS; h++)
  {
    if (!g_rain.shr[h]) continue;
    const double lo = (double)h / RAIN_SHR_PER_BIT;
    const double b = (h + 0.5) / RAIN_SHR_PER_BIT;
    if (lo < Tb)
    {
      // below the share target: never draw it in SHR. Candidates >= 16 bits
      // already counted this hash in MISS; only lower ones need adding.
      if (lo < (double)CAND_BIN_MIN_BIT) col[rainMissCol(b, Tb)] += g_rain.shr[h];
      continue;
    }
    col[rainShareCol(b, Tb, Nb, netKnown)] += g_rain.shr[h];
  }
}

static void rainTick(const MineV &m)
{
  const uint32_t now = millis();
  if (s_rainInit && (uint32_t)(now - s_rainLastMs) < RAIN_TICK_MS)
    return;
  s_rainLastMs = now;
  const uint32_t sseq = getHashSampleSeq(), hseq = getShareHistorySeq();
  const uint64_t tot = getTotalHashes();
  static uint32_t s_candCur[CAND_BIN_COUNT];
  getCandidateBins(s_candCur);
  const ShareRec *sh = m.shares; // fillMine just copied the share log (no second copy: RAM)
  static uint32_t s_rainSavedMs = 0, s_chartSeenMs = 0;
  static bool s_rainDirty = false;
  static int s_chartSeen = -1;
  if (g_rainResetReq)
  {
    g_rainResetReq = false;
    memset(&g_rain, 0, sizeof(g_rain));
    memset(s_sessionShr, 0, sizeof(s_sessionShr));
    memset(s_colPulseMs, 0, sizeof(s_colPulseMs));
    s_rainInit = false;
    s_rainDirty = false;
    rainErase(); // once per user reset (web Reset)
  }
  // persistence: debounced view, piles at most every RAIN_SAVE_MS when changed
  if ((int)g_mineChartMode != s_chartSeen) { s_chartSeen = g_mineChartMode; s_chartSeenMs = now; }
  if (s_chartSeen != s_chartSaved && (uint32_t)(now - s_chartSeenMs) >= CHART_SAVE_DEBOUNCE_MS)
    chartModeSave(s_chartSeen);
  if (s_rainDirty && (uint32_t)(now - s_rainSavedMs) >= RAIN_SAVE_MS)
  {
    rainSave();
    s_rainSavedMs = now;
    s_rainDirty = false;
  }
  if (!s_rainInit)
  {
    // baselines: count only what lands from now on (old log shares are skipped)
    s_rainInit = true;
    s_rainSampSeq = sseq;
    s_rainShareSeq = hseq;
    s_rainLastHashes = tot;
    memcpy(s_rainLastCand, s_candCur, sizeof(s_rainLastCand));
    if (!g_rain.shareUtc)
    {
      const int c = m.nShares;
      for (int i = 0; i < c; i++)
        if (sh[i].utc > g_rain.shareUtc) g_rain.shareUtc = sh[i].utc;
      if (!g_rain.shareUtc) g_rain.shareUtc = 1;
    }
    return;
  }
  const double poolD = m.poolDiff > 0 ? m.poolDiff : 0.0008;
  const bool netKnown = m.netDiffRaw > 0;
  double netD = netKnown ? m.netDiffRaw : poolD * 1e6;
  if (netD <= poolD) netD = poolD * 16.0;
  const double Tb = 32.0 + log2(poolD), Nb = 32.0 + log2(netD);
  const uint32_t newS = sseq - s_rainSampSeq;
  s_rainSampSeq = sseq;
  int got = 0;
  if (newS)
  {
    got = getHashSamples(s_sampBuf, newS > HASH_SAMP_N ? HASH_SAMP_N : (int)newS);
    for (int i = 0; i < got; i++)
    {
      const double dv = s_sampBuf[i].diff;
      if (!(dv > 0)) continue;
      g_rain.taps++;
      const int q = rainBin(32.0 + log2(dv), RAIN_TAP_PER_BIT, RAIN_TAP_BINS);
      g_rain.tap[q]++;
      s_rainDirty = true;
      if (dv >= poolD) continue; // a share: its drop comes from the share log
      const int col = rainMissCol(32.0 + log2(dv), Tb);
      s_colPulseMs[col] = now;
      if (!s_rainPendShare && s_rainPend < 0) s_rainPend = (int8_t)col;
    }
  }
  // hashes behind the samples actually read (a ring overrun drops both)
  const double dh = (double)(tot - s_rainLastHashes);
  s_rainLastHashes = tot;
  g_rain.hashes += newS ? dh * ((double)got / (double)newS) : dh;
  for (int i = 0; i < CAND_BIN_COUNT; i++)
  {
    const uint32_t dc = s_candCur[i] - s_rainLastCand[i];
    if (dc)
    {
      g_rain.cand[i] += dc;
      s_rainLastCand[i] = s_candCur[i];
      s_rainDirty = true;
      const double b = (double)CAND_BIN_MIN_BIT + (i + 0.5) / CAND_BIN_PER_BIT;
      if (b < Tb)
      {
        const int col = rainMissCol(b, Tb);
        s_colPulseMs[col] = now;
        if (!s_rainPendShare && col > s_rainPend) s_rainPend = (int8_t)col; // highlight deeper near-miss
      }
    }
  }
  if (hseq != s_rainShareSeq)
  {
    // new log entries: newer than the last counted one (a pool switch reloads
    // that pool's older log, which is skipped)
    const uint32_t newH = hseq - s_rainShareSeq;
    s_rainShareSeq = hseq;
    const int c = m.nShares;
    uint32_t top = g_rain.shareUtc;
    for (int i = c - 1; i >= 0; i--)
    {
      const ShareRec &r = sh[i];
      if (r.utc && r.utc <= g_rain.shareUtc) break;
      if (!r.utc && i < c - (int)(newH < (uint32_t)c ? newH : (uint32_t)c)) break; // clock unset: newest only
      if (!(r.diff > 0)) continue;
      const double bits = 32.0 + log2(r.diff);
      { const int sb = rainBin(bits, RAIN_SHR_PER_BIT, RAIN_SHR_BINS);
        uint16_t &c = g_rain.shr[sb]; if (c != 0xFFFF) c++;
        if (s_sessionShr[sb] != 0xFFFF) s_sessionShr[sb]++; }
      const int col = rainShareCol(bits, Tb, Nb, netKnown);
      s_colPulseMs[col] = now;
      s_rainDirty = true;
      if (!s_rainPendShare || col >= 32) { s_rainPend = (int8_t)col; s_rainPendShare = true; }
      if (r.utc > top) top = r.utc;
    }
    g_rain.shareUtc = top;
  }
}

// Pile height in rows (0..ATT_ROWS) for n hashes; *cap when past full scale.
static int rainHeight(double n, bool *cap, int rows = ATT_ROWS)
{
  *cap = false;
  if (!(n >= 1.0)) return 0;
  const double l = log2(n);
  if (l >= RAIN_FULL_LOG2) { *cap = true; return rows; }
  const int h = 1 + (int)lround((rows - 1) * l / RAIN_FULL_LOG2);
  return h > rows ? rows : h;
}

void cydSetMineChartMode(int m) { g_mineChartReq = (int8_t)(m < 0 ? 0 : (m >= MINE_CHART_N ? MINE_CHART_N - 1 : m)); }
int cydGetMineChartMode() { return g_mineChartMode; }
// Tap target for the 0 <-> 1 switch: the MISS | SHARE | BLOCK band (the old
// 15s/30s/60s tab row sat here), with a few px of slop.
static bool mineChartBandHit(int x, int y)
{
  const Rect r = mineChartRect();
  return x >= r.x && x < r.x + r.w && y >= r.y - 6 && y < r.y + 2 + 16 + 6;
}
static bool mineChartBodyHit(int x, int y)
{
  const Rect r = mineChartRect();
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
// Last accepted tap (touch task writes, /api/touchdiag reads) so a tap that
// "does nothing" can be checked against the drawn layout.
struct LastTap { int16_t x = -1, y = -1; int8_t action = 0; uint32_t ms = 0, count = 0; };
static volatile LastTap g_lastTap;
static void fmtCompact(double v, char *out, size_t n)
{
  if (v < 10000.0) snprintf(out, n, "%lu", (unsigned long)(v + 0.5));
  else if (v < 1e6) snprintf(out, n, "%.1fK", v / 1e3);
  else if (v < 1e9) snprintf(out, n, "%.1fM", v / 1e6);
  else if (v < 1e12) snprintf(out, n, "%.1fB", v / 1e9);
  else snprintf(out, n, "%.1fT", v / 1e12);
}


// ======================= Unified portrait Mine screen (Option 1) =======================
// One screen instead of the View 0 / View 1 split:
//   live 60 s pulse (View 1 radar sweep)                       y 90..138
//   nonlinear Living Histogram (View 0 rain piles), 48 columns
//   MISS | SHR | BLK (64% / 20% / 16%), pills at the top       y 143..273
//   footer cards aligned under their lanes: MISS + BEST | SHR | BLK  y 276..315
// Display task only, under g_displayMutex; same redraw budget as before
// (dots layer at most once per second, partial cell updates).
static void __attribute__((noinline)) drawUnifiedLaneCard(TFT_eSPI &d, int x0, int x1, int fy0, int ch,
                                                         const char *label, const char *value, uint32_t count,
                                                         uint16_t fg, uint16_t bg)
{
  const int w = x1 - x0 + 1;
  d.fillRoundRect(x0, dY(fy0), w, ch, 3, bg);
  d.drawRoundRect(x0, dY(fy0), w, ch, 3, fg);
  auto centered = [&](const char *t, unsigned fs, int centerY) {
    const FT_BBox bb = render.calculateBoundingBox(0, 0, fs, Align::TopLeft, Layout::Horizontal, t);
    const int tx = x0 + (w - (int)(bb.xMax - bb.xMin)) / 2 - (int)bb.xMin;
    const int ty = centerY - (int)(bb.yMax - bb.yMin) / 2 - (int)bb.yMin;
    text(d, t, tx, dY(ty), fs, fg, bg, Align::TopLeft);
  };
  auto width = [&](const char *t, unsigned fs) {
    const FT_BBox bb = render.calculateBoundingBox(0, 0, fs, Align::TopLeft, Layout::Horizontal, t);
    return (int)(bb.xMax - bb.xMin);
  };
  const int avail = w - 4; // 1 px border + 1 px clearance on each side
  unsigned lf = 11;
  while (lf > 10 && width(label, lf) > avail) lf--;
  centered(label, lf, fy0 + 12);

  char v[12];
  snprintf(v, sizeof(v), "%s", value);
  unsigned vf = 15;
  while (vf > 10 && width(v, vf) > avail) vf--;
  if (width(v, vf) > avail && count >= 10000u)
  {
    // Drop the decimal only when the usual compact value cannot fit.
    const char suffix = count >= 1000000000u ? 'B' : count >= 1000000u ? 'M' : 'K';
    const uint32_t div = suffix == 'B' ? 1000000000u : suffix == 'M' ? 1000000u : 1000u;
    snprintf(v, sizeof(v), "%lu%c", (unsigned long)(count / div), suffix);
  }
  centered(v, vf, fy0 + 27);
}

static void __attribute__((noinline)) drawUnifiedPortrait(const Rect &r, const MineV &m)
{
  (void)r;
  HashSampleRec *samp = s_sampBuf;
  const uint32_t nowMs = millis();
  const bool netKnown = m.netDiffRaw > 0;
  const double poolD = m.poolDiff > 0 ? m.poolDiff : 0.0008;
  double netD = netKnown ? m.netDiffRaw : poolD * 1e6;
  if (netD <= poolD) netD = poolD * 16.0;
  const double Tb = 32.0 + log2(poolD), Nb = 32.0 + log2(netD);
  const int tBits = (int)floor(Tb);
  const int nBits = netKnown ? (int)floor(Nb) : -1;

  // geometry
  const int xa = 8, xb = 231, W = xb - xa + 1;
  const int b32 = xa + (int)lround(W * 0.64);
  const int b78 = b32 + (int)lround(W * 0.20);
  // PULSE label + live pulse under the gauge, then the histogram directly below.
  const int labY = 86;                   // "PULSE" label row (ink starts ~4 px lower)
  const int S0 = 100, S1 = 137;           // pulse bars; baseline at S1 + 1
  const int HR = ATT_ROWS + 5;           // 33 rows fill the space freed by the ribbon
  const int hy = 143, HPY = 4, HCH = 3;  // histogram starts 4 px under the pulse baseline
  const int pillY = hy + 1, pillW = 25, pillH = 12; // pills on the histogram top rows
  const int yb = hy + (HR - 1) * HPY + HCH - 1; // 273
  const int fy0 = 276, fy1 = 315;

  static int16_t cx[48];
  static int8_t cw[48];
  {
    const int rg[3][2] = {{xa, b32 - 2}, {b32 + 1, b78 - 2}, {b78 + 1, xb}};
    for (int lane = 0; lane < 3; lane++)
    {
      const int a = rg[lane][0], span = rg[lane][1] - a + 1;
      const double pitch = span / 16.0;
      int w = (int)lround(pitch) - 1;
      if (w < 1) w = 1;
      for (int i = 0; i < 16; i++)
      {
        cx[lane * 16 + i] = (int16_t)lround(a + i * pitch);
        cw[lane * 16 + i] = (int8_t)w;
      }
    }
  }

  const double bestD0 = g_blockBestDiff > 0.0 ? g_blockBestDiff : m.bestDiffRaw;
  const double bestBitsM = bestD0 > 0.0 ? 32.0 + log2(bestD0) : -1.0;
  int bestK = -1;
  if (bestBitsM >= 0.0)
  {
    if (bestBitsM < Tb) bestK = rainMissCol(bestBitsM, Tb);
    else bestK = rainShareCol(bestBitsM, Tb, Nb, netKnown);
  }
  const uint16_t dropC = RGB565(120, 120, 120);
  auto dropDot = [&](TFT_eSPI &d, int y) {
    if (bestK < 0 || y < hy + 6 || y > yb || (y % 3) != 0) return;
    const int mx = cx[bestK] + cw[bestK] / 2;
    // leave the 32b / 78b pills and their divider lines intact
    for (int c = 1; c < 3; c++)
    {
      const int divX = c == 1 ? b32 : b78;
      if (mx == divX) return;
      if (y >= pillY - 1 && y <= pillY + pillH && mx >= divX - pillW / 2 - 1 && mx <= divX - pillW / 2 + pillW) return;
    }
    d.drawPixel(mx, dY(y), dropC);
  };

  const uint16_t laneC[3] = {C_BEST, C_CYAN, C_GOLD};
  const uint16_t kCyanWash = 0x04DF;

  // ---------------- frame: clear (threshold change / screenshot) ----------------
  char kf[64];
  snprintf(kf, sizeof(kf), "u2|%d|%d|P", tBits, nBits);
  const bool frame = need(W_PROTO_PLOT, kf);
  if (frame)
  {
    banded(0, 89, 240, 231, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(0, dY(89), 240, 231, C_BG);
      text(d, "PULSE", xa, dY(labY), 10, mix565(C_DIM, C_BG, 120), C_BG, Align::TopLeft);
    });
    done(W_PROTO_PLOT, kf);
    wkey[W_ATT_DOTS] = "";
    wkey[W_ATT_BINS] = "";
    wkey[W_ATT_PILLS] = "";
  }

  // ---------------- live data layer (at most once per second) ----------------
  char kd[40];
  snprintf(kd, sizeof(kd), "ud|%lu", (unsigned long)(nowMs / ATT_DOTS_MIN_MS));
  static bool s_uFull = true;
  if (frame) s_uFull = true;
  if (need(W_ATT_DOTS, kd))
  {
    const bool full = s_uFull || shotOn;

    // ===== pulse: 60 s per-second max bits (View 1 radar sweep) =====
    {
      const uint32_t nowSec = nowMs / 1000u;
      static float mxb[60];
      static uint8_t shf1[60];
      static float shb[60];
      getCandidateSecMax(nowSec, mxb);
      for (int i = 0; i < 60; i++) { shf1[i] = 0; shb[i] = -1.0f; }
      const int nSamp = getHashSamples(samp, HASH_SAMP_N);
      for (int i = 0; i < nSamp; i++)
      {
        const bool cand = samp[i].diff < 0;
        const double dv = cand ? -samp[i].diff : samp[i].diff;
        if (dv >= poolD || !(dv > 0)) continue;
        const double bits = 32.0 + log2(dv);
        const uint32_t sec = samp[i].ms / 1000u;
        if (sec <= nowSec && (nowSec - sec) < 60u)
        {
          const int sl = (int)(sec % 60u);
          if (bits > mxb[sl]) mxb[sl] = (float)bits;
        }
      }
      {
        const uint32_t nowU = m.nowUtc;
        for (int i = 0; i < m.nShares; i++)
        {
          const ShareRec &sr = m.shares[i];
          if (!sr.utc || !nowU || sr.diff <= 0) continue;
          const uint32_t age = nowU > sr.utc ? nowU - sr.utc : 0;
          if (age >= 60u) continue;
          const int sl = (int)((nowSec - age) % 60u);
          const double bits = 32.0 + log2(sr.diff);
          if (bits < Tb)
          {
            if (bits > mxb[sl]) mxb[sl] = (float)bits; // below share target: ordinary pulse bar
            continue;
          }
          shf1[sl] |= sr.accepted ? 1 : 2;
          if (bits > shb[sl]) shb[sl] = (float)bits;
        }
      }
      // Auto-scale on the median burst, so low outliers don't push normal bars
      // to the top. Normal bursts fill ~65-85% of the strip height.
      static float scaleV[60];
      int scaleN = 0;
      for (int i = 0; i < 60; i++)
      {
        const float v = shf1[i] ? shb[i] : mxb[i];
        if (v >= 0.0f)
        {
          int j = scaleN++;
          while (j > 0 && scaleV[j - 1] > v) { scaleV[j] = scaleV[j - 1]; j--; }
          scaleV[j] = v;
        }
      }
      static float s_pulseCentre = -100.0f;
      static uint32_t s_pulseScaleMs = 0;
      const float wantCentre = scaleN > 0 ? scaleV[scaleN / 2] : 18.0f;
      float centre = s_pulseCentre;
      bool rescale = false;
      const float drift = fabsf(wantCentre - centre);
      if (centre < -50.0f || drift >= 2.0f ||
          (drift >= 0.75f && (uint32_t)(nowMs - s_pulseScaleMs) >= 5000u))
      {
        centre = wantCentre;
        rescale = true;
        if (!shotOn) { s_pulseCentre = centre; s_pulseScaleMs = nowMs; }
      }
      const double lo = centre - 8.4, hi = lo + 12.0; // median at 70%
      auto yOf = [&](double b) -> int {
        if (b < lo) b = lo;
        if (b > hi) b = hi;
        return S1 - (int)((b - lo) * (S1 - S0 - 2) / (hi - lo));
      };
      const int yT = yOf(Tb);
      const double bestD = g_blockBestDiff > 0.0 ? g_blockBestDiff : m.bestDiffRaw;
      const bool hasBest = bestD > 0.0;
      const int yBest = hasBest ? yOf(32.0 + log2(bestD)) : -1;
      // one subtle dim reference line: average of the per-second pulse peaks.
      // cyan / orange stay reserved for the 32b share and 78b block lines.
      double refSum = 0.0; int refN = 0;
      for (int i = 0; i < 60; i++) if (mxb[i] >= 0.0f) { refSum += mxb[i]; refN++; }
      const bool hasRef = refN >= 5;
      const int yRef = hasRef ? yOf(refSum / refN) : -1;
      const uint16_t refC = mix565(C_DIM, C_BG, 110);
      (void)yT; (void)yBest; (void)hasBest;
      {
        float nowV = -1.0f;
        for (int back = 1; back <= 3 && nowV < 0.0f; back++)
        {
          const int sl = (int)((nowSec + 60u - back) % 60u);
          nowV = shf1[sl] ? shb[sl] : mxb[sl];
        }
        char rd[20];
        if (nowV >= 0.0f) snprintf(rd, sizeof(rd), "NOW %.1fb", (double)nowV);
        else snprintf(rd, sizeof(rd), "NOW --");
        static char s_rdDrawn[20] = "";
        if (full || strcmp(s_rdDrawn, rd) != 0)
        {
          banded(xb - 79, 89, 80, S0 - 89, C_BG, [&] {
            TFT_eSPI &d = out();
            d.fillRect(xb - 79, dY(89), 80, S0 - 89, C_BG);
            text(d, rd, xb + 1, dY(labY), 10, mix565(C_DIM, C_BG, 120), C_BG, Align::TopRight);
          });
          if (!shotOn) snprintf(s_rdDrawn, sizeof(s_rdDrawn), "%s", rd);
        }
      }
      auto slotX = [&](int i) { return xa + i * W / 60; };
      auto drawSlot = [&](TFT_eSPI &d, int sl, bool cursor) {
        const int xA = slotX(sl), w = slotX(sl + 1) - xA;
        d.fillRect(xA, dY(S0), w, S1 - S0 + 1, C_BG);
        for (int x = xA; x < xA + w; x++)
          if (hasRef && (x & 3) < 2) d.drawPixel(x, dY(yRef), refC);
        (void)cursor;
        if (shf1[sl])
        {
          const int y = yOf(shb[sl]);
          if (shf1[sl] & 1) d.fillRect(xA, dY(y), w - 1, S1 - y + 1, (uint16_t)0x07FF);
          else d.drawRect(xA, dY(y), w - 1, S1 - y + 1, (uint16_t)0x07FF);
        }
        else if (mxb[sl] >= 0.0f)
        {
          const int y = yOf(mxb[sl]);
          double f = Tb > 16.0 ? (mxb[sl] - 16.0) / (Tb - 16.0) : 1.0;
          if (f < 0.0) f = 0.0;
          if (f > 1.0) f = 1.0;
          const uint16_t c = mix565(C_BEST, C_BG, (uint8_t)(255.0 * (1.0 - (0.35 + 0.65 * f))));
          d.fillRect(xA, dY(y), w - 1, S1 - y + 1 < 1 ? 1 : S1 - y + 1, c);
        }
      };
      if (full || rescale)
      {
        banded(xa, S0, W, S1 - S0 + 3, C_BG, [&] {
          TFT_eSPI &d = out();
          d.fillRect(xa, dY(S0), W, S1 - S0 + 3, C_BG);
          for (int sl = 0; sl < 60; sl++) drawSlot(d, sl, sl == (int)(nowSec % 60u));
          d.drawFastHLine(xa, dY(S1 + 1), W, mix565(C_DIM, C_BG, 180));
        });
      }
      else
      {
        for (int back = 2; back >= 0; back--)
        {
          const int sl = (int)((nowSec + 60u - back) % 60u);
          const int xA = slotX(sl), w = slotX(sl + 1) - xA;
          banded(xA, S0, w, S1 - S0 + 1, C_BG, [&] { drawSlot(out(), sl, back == 0); });
        }
      }
    }

    // ===== Living Histogram (View 0 rain piles), proportional columns =====
    {
      static uint8_t s_hD[48], s_eD[48], s_pD[48];
      static uint8_t hNow[48], eNow[48], pNow[48]; // static: screenshot runs on the small web task stack
      {
        static float colN[48];
        rainColumns(Tb, Nb, netKnown, colN);
        for (int k = 16; k < 48; k++) colN[k] = 0;
        const AttemptCounters laneAc = getAttemptCounters();
        for (int h = 0; h < RAIN_SHR_BINS; h++)
        {
          if (!s_sessionShr[h]) continue;
          const double lo = (double)h / RAIN_SHR_PER_BIT;
          if (lo < Tb) continue;
          const int k = rainShareCol(lo + 0.25, Tb, Nb, netKnown);
          if (k >= 32 && laneAc.blocks == 0) continue;
          if (k >= 16 && k < 32 && laneAc.found == 0) continue;
          colN[k] += s_sessionShr[h];
        }
        const double missW = rainMissW(Tb);
        const double shareW = (netKnown && Nb > Tb) ? (Nb - Tb) / 16.0 : 1.0;
        for (int k = 0; k < 48; k++)
        {
          bool cap = false;
          const int h = rainHeight(colN[k], &cap, HR);
          hNow[k] = (uint8_t)(h | (cap ? 0x80 : 0));
          double lo = 0.0, hi = 0.0;
          if (k < 16) { lo = k * missW; hi = (k + 1) * missW; }
          else if (k < 32) { lo = Tb + (k - 16) * shareW; hi = lo + shareW; }
          else { lo = Nb + (k - 32); hi = lo + 1.0; }
          const double expN = g_rain.hashes > 0.0 ? g_rain.hashes * (exp2(-lo) - exp2(-hi)) : 0.0;
          bool ecap = false;
          eNow[k] = (uint8_t)rainHeight(expN, &ecap, HR);
          const uint32_t pm = s_colPulseMs[k];
          pNow[k] = (h > 0 && pm && (uint32_t)(nowMs - pm) < 2000u) ? (uint8_t)(4u - ((nowMs - pm) / 500u)) : 0;
        }
      }
      const uint16_t emptyC[3] = {mix565(C_BEST, C_BG, 232), mix565(0x04DF, C_BG, 205), mix565(C_GOLD, C_BG, 232)};
      const uint16_t pileC[3] = {mix565(C_BEST, C_BG, 118), mix565(0x04DF, C_BG, 90), mix565(C_GOLD, C_BG, 118)};
      const uint16_t topC[3] = {C_BEST, (uint16_t)0x07FF, C_GOLD};
      const uint16_t expC = mix565(0xFFFF, C_BG, 120);
      auto cellC = [&](uint8_t hv, uint8_t pv, int lane, int j) -> uint16_t {
        const int h = hv & 0x3F, jb = HR - 1 - j;
        if (jb >= h) return emptyC[lane];
        if (jb == h - 1) return topC[lane]; // plain cap: no white / pulse highlights
        return pileC[lane];
      };
      auto drawCell = [&](TFT_eSPI &d, int k, int j, uint8_t hv, uint8_t ev, uint8_t pv) {
        const int lane = k / 16, x = cx[k], y = hy + j * HPY;
        d.fillRect(x, dY(y), cw[k], HCH, cellC(hv, pv, lane, j));
        (void)ev;
        if (k == bestK && (HR - 1 - j) >= (hv & 0x3F))
          for (int yy = y; yy < y + HCH; yy++) dropDot(d, yy);
      };
      const Rect q1{b32 - pillW / 2 - 1, pillY - 1, pillW + 2, pillH + 2};
      const Rect q2{b78 - pillW / 2 - 1, pillY - 1, pillW + 2, pillH + 2};
      auto inPillU = [&](int k, int j) {
        const int x = cx[k], y = hy + j * HPY;
        for (const Rect *p : {&q1, &q2})
          if (x + cw[k] > p->x && x < p->x + p->w && y + HCH > p->y && y < p->y + p->h) return true;
        return false;
      };
      auto dividers = [&](TFT_eSPI &d, int y0, int y1) {
        d.drawFastVLine(b32, dY(y0), y1 - y0 + 1, C_CYAN);
        d.drawFastVLine(b78, dY(y0), y1 - y0 + 1, C_GOLD);
      };
      if (full)
      {
        banded(xa, hy, W, yb - hy + 1, C_BG, [&] {
          TFT_eSPI &d = out();
          d.fillRect(xa, dY(hy), W, yb - hy + 1, C_BG);
          for (int j = 0; j < HR; j++)
            for (int k = 0; k < 48; k++) drawCell(d, k, j, hNow[k], eNow[k], pNow[k]);
          if (bestK >= 0)
          {
            const int top = hy + (HR - (hNow[bestK] & 0x3F)) * HPY;
            for (int y = hy + 6; y < top; y++) dropDot(d, y);
          }
          dividers(d, hy, yb);
        });
        banded(xa, yb + 2, W, 1, C_BG, [&] { out().drawFastHLine(xa, dY(yb + 2), W, mix565(C_DIM, C_BG, 190)); });
      }
      else
      {
        for (int k = 0; k < 48; k++)
        {
          if (hNow[k] == s_hD[k] && eNow[k] == s_eD[k] && pNow[k] == s_pD[k]) continue;
          for (int j = 0; j < HR; j++)
          {
            const bool expNow = eNow[k] > 0 && j == HR - (int)eNow[k];
            const bool expOld = s_eD[k] > 0 && j == HR - (int)s_eD[k];
            if (cellC(hNow[k], pNow[k], k / 16, j) == cellC(s_hD[k], s_pD[k], k / 16, j) && expNow == expOld) continue;
            if (inPillU(k, j)) continue;
            banded(cx[k], hy + j * HPY, cw[k], HCH, C_BG, [&] { drawCell(out(), k, j, hNow[k], eNow[k], pNow[k]); });
          }
        }
      }
      if (!shotOn)
      {
        s_rainPend = -1;
        memcpy(s_hD, hNow, sizeof(s_hD));
        memcpy(s_eD, eNow, sizeof(s_eD));
        memcpy(s_pD, pNow, sizeof(s_pD));
      }
    }
    banded(xa, 89, 60, S0 - 89, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(xa, dY(89), 60, S0 - 89, C_BG);
      text(d, "PULSE", xa, dY(labY), 10, mix565(C_DIM, C_BG, 120), C_BG, Align::TopLeft);
    });
    if (!shotOn) s_uFull = false;
    done(W_ATT_DOTS, kd);
  }

  // ---------------- pills 32b / 78b + single BEST marker ----------------
  char kp[40];
  snprintf(kp, sizeof(kp), "up|%d|%d|%d", tBits, nBits, bestK);
  static int s_bestKDrawn = -2;
  if (need(W_ATT_PILLS, kp) || (!shotOn && s_bestKDrawn != bestK))
  {
    banded(xa, hy, W, pillH + 3, C_BG, [&] {
      TFT_eSPI &d = out();
      for (int j = 0; j < 4; j++)
        for (int k = 0; k < 48; k++)
        {
          const int lane = k / 16;
          d.fillRect(cx[k], dY(hy + j * HPY), cw[k], HCH, mix565(lane == 1 ? (uint16_t)0x04DF : laneC[lane], C_BG, lane == 1 ? 205 : 232));
        }
      for (int c = 1; c < 3; c++)
      {
        const int divX = c == 1 ? b32 : b78;
        char num[8];
        const int b = c == 1 ? tBits : nBits;
        if (b < 0) snprintf(num, sizeof(num), "--");
        else snprintf(num, sizeof(num), "%db", b > 999 ? 999 : b);
        const uint16_t fill = c == 1 ? (uint16_t)0x07FF : laneC[c];
        int px = divX - pillW / 2;
        if (px + pillW > xb + 1) px = xb + 1 - pillW;
        d.drawFastVLine(divX, dY(hy), pillH + 3, laneC[c]);
        d.fillRoundRect(px, dY(pillY), pillW, pillH, 3, fill);
        const unsigned pfs = 8;
        const FT_BBox bb = render.calculateBoundingBox(0, 0, pfs, Align::TopLeft, Layout::Horizontal, num);
        const int tx = px + (pillW - (int)(bb.xMax - bb.xMin)) / 2 - (int)bb.xMin;
        const int ty = pillY + (pillH - (int)(bb.yMax - bb.yMin)) / 2 - (int)bb.yMin;
        text(d, num, tx, dY(ty), pfs, 0x0000, fill, Align::TopLeft);
      }
      if (bestK >= 0)
      {
        const int mx = cx[bestK] + cw[bestK] / 2;
        d.fillTriangle(mx - 3, dY(hy), mx + 3, dY(hy), mx, dY(hy + 4), (uint16_t)0xFFFF);
        for (int y = hy + 6; y < hy + pillH + 3; y++) dropDot(d, y);
      }
    });
    s_bestKDrawn = bestK;
    done(W_ATT_PILLS, kp);
    wkey[W_ATT_DOTS] = ""; s_uFull = true;
  }

  // ---------------- footer: lane-aligned MISS + BEST bits | SHR | BLK ----------------
  const AttemptCounters ac = getAttemptCounters();
  const double bestD = g_blockBestDiff > 0.0 ? g_blockBestDiff : m.bestDiffRaw;
  char hs[16], bs[20];
  fmtCompact(ac.missSession, hs, sizeof(hs));
  if (bestD > 0.0) snprintf(bs, sizeof(bs), "BEST %.1fb", 32.0 + log2(bestD));
  else snprintf(bs, sizeof(bs), "BEST --");
  char sv[12], bv[12];
  fmtCompact((double)ac.found, sv, sizeof(sv));
  fmtCompact((double)ac.blocks, bv, sizeof(bv));
  char kb[80];
  snprintf(kb, sizeof(kb), "ub|%s|%s|%s|%s|%s", hs, bs, sv, bv, m.coin);
  if (need(W_ATT_BINS, kb))
  {
    banded(0, fy0 - 2, 240, fy1 - fy0 + 5, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(0, dY(fy0 - 2), 240, fy1 - fy0 + 5, C_BG);
      const int ch = fy1 - fy0 + 1;
      // wide primary card
      const uint16_t cardBg = mix565(C_BEST, C_BG, 222);
      d.fillRoundRect(xa, dY(fy0), b32 - xa, ch, 4, cardBg);
      d.drawRoundRect(xa, dY(fy0), b32 - xa, ch, 4, C_BEST);
      unsigned vs = 22;
      while (vs > 12 && textW(hs, vs) > 62) vs--;
      text(d, hs, 16, dY(fy0), vs, C_BEST, cardBg, Align::TopLeft);
      const int hw = textW(hs, vs);
      text(d, "MISS", 16 + hw + 6, dY(fy0 + 4), 11, C_BEST, cardBg, Align::TopLeft);
      text(d, bs, 16, dY(fy0 + 21), 11, C_TEXT, cardBg, Align::TopLeft);
      {
        // same white downward triangle as the BEST marker on the histogram
        const FT_BBox bb = render.calculateBoundingBox(0, 0, 11, Align::TopLeft, Layout::Horizontal, bs);
        const int tx = 16 + (int)bb.xMax + 5;
        const int ty = fy0 + 21 + (int)(bb.yMin + bb.yMax) / 2 - 1;
        d.fillTriangle(tx, dY(ty), tx + 4, dY(ty), tx + 2, dY(ty + 2), (uint16_t)0xFFFF);
      }
      // Narrow cards sit directly under their histogram lanes; the divider
      // columns (b32, b78) remain as the gaps between adjacent cards.
      const uint16_t sBg = mix565(kCyanWash, C_BG, 190), bBg = mix565(C_GOLD, C_BG, 196);
      drawUnifiedLaneCard(d, b32 + 1, b78 - 1, fy0, ch, "SHR", sv, ac.found, C_CYAN, sBg);
      drawUnifiedLaneCard(d, b78 + 1, xb, fy0, ch, "BLK", bv, ac.blocks, C_GOLD, bBg);
    });
    done(W_ATT_BINS, kb);
  }
}

static void __attribute__((noinline)) drawSharesFigure(const Rect &r, const MineV &m)
{
  const bool P = isPortrait();

  // Samples read directly here (not carried in MineV): keeps the paint struct
  // small so the screenshot path doesn't overflow the web task stack.
  HashSampleRec *samp = s_sampBuf; // shared with rainTick (same task / display mutex)
  const uint32_t nowMs = millis();

  const bool netKnown = m.netDiffRaw > 0;
  const double poolD = m.poolDiff > 0 ? m.poolDiff : 0.0008;
  double netD = netKnown ? m.netDiffRaw : poolD * 1e6;
  if (netD <= poolD) netD = poolD * 16.0;

  char netS[16], poolS[16];
  if (netKnown) fmtDiff(netD, netS, sizeof(netS)); else snprintf(netS, sizeof(netS), "net");
  fmtDiff(poolD, poolS, sizeof(poolS));

  const uint32_t win = ATT_WIN_SEC;
  const double LMIN = -9.632959861; // log10(2^-32): smallest possible difficulty
  const double lPool = log10(poolD), lNet = log10(netD);
  const uint16_t tapCol = mix565(C_BEST, C_BG, 110);
  const uint16_t candCol = C_BEST;

  // PERF: the plot is split into three layers with separate keys. Measured:
  // repainting the whole 228x222 figure (all its text) every second starved
  // the stratum/job feed (chunk gaps ~28M cycles, ~690 KH/s vs ~930 without).
  //  frame : lane header band -- only on threshold/window change
  //  dots  : text-free point layer -- at most once per second
  //  bins  : counters -- on share/block change, MISS value at most every 5 s
  char kf[96];
  snprintf(kf, sizeof(kf), "rf5|%s|%s|%u|%d|%u|%u", netS, poolS, (unsigned)recEpoch, P ? 1 : 0, (unsigned)win,
           (unsigned)g_mineChartMode);
  const bool frame = need(W_PROTO_PLOT, kf);

  if (P)
  {
    // Unified single screen (Option 1): pulse + living histogram + asymmetric footer.
    drawUnifiedPortrait(r, m);
    return;
  }

  if (!P)
  {
    char kl[48];
    snprintf(kl, sizeof(kl), "%s|%lu", kf, (unsigned long)(nowMs / (2 * ATT_DOTS_MIN_MS)));
    if (!need(W_PROTO_PLOT, kl)) return;
    const int nSamp = getHashSamples(samp, HASH_SAMP_N);
    banded(r.x, r.y, r.w, r.h, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(r.x, dY(r.y), r.w, r.h, C_BG);
      // Compact landscape fallback (device runs portrait): misses only, by time.
      const int x0 = r.x + 6, x1 = r.x + r.w - 6, yT = r.y + 6, yB = r.y + r.h - 6;
      for (int i = 0; i < nSamp; i++)
      {
        const bool cand = samp[i].diff < 0;
        const double dv = cand ? -samp[i].diff : samp[i].diff;
        const uint32_t age = nowMs - samp[i].ms;
        if (age > win * 1000u || dv >= poolD || !(dv > 0)) continue;
        double t = (log10(dv) - LMIN) / (lPool - LMIN); if (t < 0) t = 0; if (t > 1) t = 1;
        int x = x0 + (int)(t * (x1 - x0));
        int y = yT + (int)((uint64_t)age * (yB - yT) / (win * 1000u));
        d.fillRect(x, dY(y), 2, 2, cand ? candCol : tapCol);
      }
    });
    done(W_PROTO_PLOT, kl);
    return;
  }

  // ---- portrait geometry (shared by the layers) ----
  const int ageW = 3; // no NOW / -30s / -60s labels: lanes use the full width
  const int x0 = r.x + 2;
  const int x1 = r.x + r.w - ageW;
  const int colW = (x1 - x0) / 3;
  const int cratesH = 44; // flat outlined bins
  const int cratesTop = r.y + r.h - cratesH - 2;
  const int yHdr = r.y + 2; // panel top is just the lane band (no title / tabs)
  const int hdrH = 16;        // MISS | SHARE | BLOCK band
  const int yTop = yHdr + hdrH + 5; // NOW
  const int yBot = cratesTop - 9;
  const int H = yBot - yTop;
  const int yMid = (yTop + yBot) / 2;
  // Spectrogram grid: ONE cell pitch for all three lanes. 9 px pitch = an
  // 8x8 cell + 1 px gap; ATT_ROWS rows x 8 bit-bucket columns per lane.
  const int GRID_CELL = 9;
  const int nCellX = (colW - 1) / GRID_CELL;          // 8 cells per 74 px lane
  const int nCellY = H / GRID_CELL;                    // 16 rows for 60 s
  const int gridW = nCellX * GRID_CELL + 1, gridH = nCellY * GRID_CELL + 1;
  const int gox = (colW - gridW) / 2;                  // grid centred in each lane
  const int goy = yTop + (H + 1 - gridH) / 2;
  // Screen 0 (K squares): 16 columns per lane at a 4 px pitch, ATT_ROWS (28)
  // rows at a 5 px pitch; every cell is a 3x3 square. 28 x 5 px fills the body
  // height for 60 s while keeping a row >= 2 s (full repaint at most every 2.1 s).
  const int SPEC_PX = 4;                               // column pitch
  const int SPEC_PY = 5;                               // row pitch
  const int SPEC_NX = 16;                              // columns per lane
  const int SPEC_W = 3, SPEC_H = 3;                    // square cell
  const int gox0 = (colW - (SPEC_NX * SPEC_PX + 1)) / 2;
  // An odd spare pixel per lane can't be split: the right lane puts it on its
  // left (mirror of the left lane) so the grid's outer margins are equal.
  const int goxOdd = ((colW - 1) - ((SPEC_NX - 1) * SPEC_PX + SPEC_W)) & 1; // spare ink px between dividers
  auto goxL = [&](int lane) { return gox0 + (lane == 2 ? goxOdd : 0); };
  const int goyS = yTop + (H - ((ATT_ROWS - 1) * SPEC_PY + SPEC_H)) / 2; // top of row 0

  // lane look (mockup): faint per-lane tint, dashed dividers in the accent of
  // the lane to their right, target-bit pills sitting on them
  const uint16_t laneC[3] = {C_BEST, C_CYAN, C_GOLD};
  // cyan washes start from a bluer cyan: 0x07FF darkened in RGB565 drifts green
  const uint16_t kCyanWash = 0x04DF;
  const uint16_t hdrTint[3] = {mix565(C_BEST, C_BG, 196), mix565(kCyanWash, C_BG, 190), mix565(C_GOLD, C_BG, 196)};
  const uint16_t bodyTint[3] = {mix565(C_BEST, C_BG, 222), mix565(0x041F, C_BG, 218), mix565(C_GOLD, C_BG, 222)};
  const uint16_t gridC[3] = {mix565(C_BEST, C_BG, 200), mix565(0x041F, C_BG, 202), mix565(C_GOLD, C_BG, 200)};
  const uint16_t divC[3] = {0, mix565(C_CYAN, C_BG, 40), mix565(C_GOLD, C_BG, 40)};
  // divider pills: compact horizontal rounded pill ("32b" / "78b") anchored at
  // the top of each divider just under the lane headers; odd width centres on
  // the 1 px divider line.
  const int pillW = 25, pillH = 11;
  // Pill mask: snapped to whole grid cells around the pill so no cell is ever
  // sliced in half. The body never paints inside it; the pill layer paints the
  // backing strip and pill on top of the divider.
  const int pillRows = 3; // 3 x 5 px rows (13 px tall): 11 px pill + 1 px top/bottom margin
  const int pillRow0 = 0;
  auto pillRect = [&](int c) -> Rect {
    const int divX = x0 + c * colW;
    int L = divX - pillW / 2 - 1, R = divX + pillW / 2 + 1; // inclusive
    for (int lane = c - 1; lane <= c; lane++)
      for (int kk = 0; kk < SPEC_NX; kk++)
      {
        const int bx = x0 + lane * colW + goxL(lane) + kk * SPEC_PX + 1, bxe = bx + SPEC_W - 1;
        if (bxe >= divX - pillW / 2 - 1 && bx <= divX + pillW / 2 + 1)
        {
          if (bx < L) L = bx;
          if (bxe > R) R = bxe;
        }
      }
    return Rect{L, goyS + pillRow0 * SPEC_PY, R - L + 1, (pillRows - 1) * SPEC_PY + SPEC_H};
  };
  static uint16_t s_winShares = 0, s_winBlocks = 0; // counted on the dots tick (<= 1/s)
  static bool s_dotsFull = true;     // next dots pass repaints every row
  static uint32_t s_lastRowEpoch = 0; // row epoch the panel shows

  // ================= frame layer =================
  if (frame)
  {
    banded(r.x, r.y, r.w, yTop - 1 - r.y, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(r.x, dY(r.y), r.w, yTop - 1 - r.y, C_BG);
      // Header band: only the three lane names (thresholds live in /api/status)
      const char *colN[3] = {"MISS", "SHARE", "BLOCK"};
      // Labels centred on their ink box (font metrics, not advance widths):
      // horizontally between the lane's dividers, vertically inside the
      // band's 1 px outline. One shared vertical offset keeps a common baseline.
      const unsigned hdrFs = 11;
      FT_BBox bb[3];
      long inkTop = 1L << 20, inkBot = -(1L << 20);
      for (int c = 0; c < 3; c++)
      {
        bb[c] = render.calculateBoundingBox(0, 0, hdrFs, Align::TopLeft, Layout::Horizontal, colN[c]);
        if (bb[c].yMin < inkTop) inkTop = bb[c].yMin;
        if (bb[c].yMax > inkBot) inkBot = bb[c].yMax;
      }
      const int inTop = yHdr + 1, inH = hdrH - 2;                   // inside the outline
      const int ty = inTop + (inH - (int)(inkBot - inkTop)) / 2 - (int)inkTop;
      for (int c = 0; c < 3; c++)
      {
        d.fillRect(x0 + c * colW, dY(yHdr), colW, hdrH, hdrTint[c]);
        const int inL = x0 + c * colW + 1, inW = colW - 1;            // between dividers
        const int tx = inL + (inW - (int)(bb[c].xMax - bb[c].xMin)) / 2 - (int)bb[c].xMin;
        text(d, colN[c], tx, dY(ty), hdrFs, laneC[c], hdrTint[c], Align::TopLeft);
      }
      d.drawRect(x0, dY(yHdr), 3 * colW + 1, hdrH, mix565(C_DIM, C_BG, 150));
      // target lines (share target cyan, network target gold) run through the band
      for (int c = 1; c < 3; c++) d.drawFastVLine(x0 + c * colW, dY(yHdr), hdrH, laneC[c]);
    });
    // right edge strip (the old age-label gutter): plain background
    banded(x1 + 1, yTop - 1, r.x + r.w - x1 - 1, yBot - yTop + 2, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(x1 + 1, dY(yTop - 1), r.x + r.w - x1 - 1, yBot - yTop + 2, C_BG);
    });
    if (g_mineChartMode == 1)
    {
      // View 1 (Hunt & Chase) axis: bucket ticks + sparse labels at the live thresholds
      const int yLab = yBot - ATT_LABEL_H + 1;
      char tl[8];
      snprintf(tl, sizeof(tl), "%d", (int)floor(32.0 + log2(poolD)));
      banded(x0, yLab, x1 - x0 + 1, yBot - yLab + 2, C_BG, [&] {
        TFT_eSPI &d = out();
        d.fillRect(x0, dY(yLab), x1 - x0 + 1, yBot - yLab + 2, C_BG);
        for (int k = 0; k <= 24; k++)
        {
          const int lane = k / 8, kk = k % 8;
          const int x = (k == 24) ? x0 + 3 * colW : x0 + lane * colW + gox + kk * GRID_CELL;
          d.drawFastVLine(x, dY(yLab), 2, mix565(C_DIM, C_BG, 60));
        }
        struct L { const char *t; int k; uint16_t c; } labs[4] = {
            {"0", 0, C_BEST}, {"16", 4, C_BEST}, {tl, 8, C_CYAN}, {"NET", 16, C_GOLD}};
        for (const L &l : labs)
        {
          const int lane = l.k / 8, kk = l.k % 8;
          text(d, l.t, x0 + lane * colW + gox + kk * GRID_CELL + 2, dY(yLab + 1), 8, l.c, C_BG);
        }
      });
    }
    // gap between dots and bins
    banded(r.x, yBot + 1, r.w, cratesTop - 3 - yBot - 1, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(r.x, dY(yBot + 1), r.w, cratesTop - 3 - yBot - 1, C_BG);
    });
    done(W_PROTO_PLOT, kf);
    wkey[W_ATT_DOTS] = "";
    wkey[W_ATT_BINS] = "";
    wkey[W_ATT_PILLS] = "";
    s_dotsFull = true; // frame repainted: next dots pass repaints the whole body
  }

  // ================= dots layer (no text) =================
  char kd[40];
  snprintf(kd, sizeof(kd), "d|%lu|%u", (unsigned long)(nowMs / ATT_DOTS_MIN_MS), (unsigned)win);
  if (need(W_ATT_DOTS, kd))
  {
    const int nSamp = getHashSamples(samp, HASH_SAMP_N);
    {
      // shares / blocks inside the window, for the divider pills
      uint16_t ns = 0, nb = 0;
      const uint32_t nowU = m.nowUtc;
      for (int i = 0; i < m.nShares; i++)
      {
        const ShareRec &s = m.shares[i];
        if (!s.utc || !nowU || s.diff <= 0) continue;
        if ((nowU > s.utc ? nowU - s.utc : 0) > win) continue;
        if (netKnown && s.diff >= netD) nb++; else ns++;
      }
      s_winShares = ns; s_winBlocks = nb;
    }
    if (g_mineChartMode == 0)
    {
    // ---- View 0: Living Histogram (Rain Piles + Live Pulse & Sparks) ----
    // Full paint only on a frame / screenshot; otherwise only the cells whose
    // colour changed (pile top, expected-slope row, or cap pulse decay) are pushed.
    static uint8_t s_rainDrawn[48];  // drawn height | 0x80 when capped
    static uint8_t s_expDrawn[48];   // drawn expected-slope height (0..ATT_ROWS)
    static uint8_t s_pulseDrawn[48]; // drawn cap pulse level (0..4)
    uint8_t hNow[48];
    uint8_t eNow[48];
    uint8_t pNow[48];
    {
      // static: a web screenshot renders this from the web server task, whose
      // stack has no room for 400 more bytes; both callers hold g_displayMutex.
      static float colN[48];
      const double Tb = 32.0 + log2(poolD), Nb = 32.0 + log2(netD);
      rainColumns(Tb, Nb, netKnown, colN);
      const double missW = rainMissW(Tb);
      const double shareW = (netKnown && Nb > Tb) ? (Nb - Tb) / 16.0 : 1.0;
      for (int k = 0; k < 48; k++)
      {
        bool cap = false;
        const int h = rainHeight(colN[k], &cap);
        hNow[k] = (uint8_t)(h | (cap ? 0x80 : 0));
        double lo = 0.0, hi = 0.0;
        if (k < 16) { lo = k * missW; hi = (k + 1) * missW; }
        else if (k < 32) { lo = Tb + (k - 16) * shareW; hi = lo + shareW; }
        else { lo = Nb + (k - 32); hi = lo + 1.0; }
        const double expN = g_rain.hashes > 0.0 ? g_rain.hashes * (exp2(-lo) - exp2(-hi)) : 0.0;
        bool ecap = false;
        eNow[k] = (uint8_t)rainHeight(expN, &ecap);
        // Column-cap pulse: flares bright white/neon on hit and decays over ~2s
        const uint32_t pm = s_colPulseMs[k];
        if (h > 0 && pm && (uint32_t)(nowMs - pm) < 2000u)
        {
          const uint32_t age = nowMs - pm;
          pNow[k] = (uint8_t)(4u - (age / 500u)); // 4 -> 3 -> 2 -> 1 -> 0
        }
        else
          pNow[k] = 0;
      }
    }
    const uint16_t emptyC[3] = {mix565(C_BEST, C_BG, 232), mix565(0x04DF, C_BG, 205), mix565(C_GOLD, C_BG, 232)};
    const uint16_t pileC[3] = {mix565(C_BEST, C_BG, 118), mix565(0x04DF, C_BG, 90), mix565(C_GOLD, C_BG, 118)};
    const uint16_t topC[3] = {C_BEST, (uint16_t)0x07FF, C_GOLD};
    const uint16_t expC = mix565(0xFFFF, C_BG, 120); // faint 1 px dotted expected-slope guide
    auto cellC = [&](uint8_t hv, uint8_t pv, int lane, int j) -> uint16_t {
      const int h = hv & 0x3F, jb = ATT_ROWS - 1 - j; // jb 0 = bottom row
      if (jb >= h) return emptyC[lane];
      if (jb == h - 1)
      {
        if (hv & 0x80) return (uint16_t)0xFFFF;
        return pv ? mix565(topC[lane], (uint16_t)0xFFFF, (uint8_t)(pv * 58)) : topC[lane];
      }
      return pileC[lane];
    };
    auto drawRainCell = [&](TFT_eSPI &d, int x, int y, uint8_t hv, uint8_t ev, uint8_t pv, int lane, int j) {
      d.fillRect(x, dY(y), SPEC_W, SPEC_H, cellC(hv, pv, lane, j));
      if (ev > 0 && j == ATT_ROWS - (int)ev)
      {
        const int yd = dY(y + 1);
        d.drawPixel(x, yd, expC);
        d.drawPixel(x + 2, yd, expC);
      }
    };
    const Rect p1 = pillRect(1), p2 = pillRect(2);
    auto inPill = [&](int x, int y) {
      for (const Rect *p : {&p1, &p2})
        if (x + SPEC_W > p->x && x < p->x + p->w && y + SPEC_H > p->y && y < p->y + p->h) return true;
      return false;
    };
    const bool fullR = s_dotsFull || shotOn;
    if (fullR)
    {
      auto body = [&] {
        TFT_eSPI &d = out();
        d.fillRect(x0, dY(yTop - 1), x1 - x0 + 1, yBot - yTop + 2, C_BG);
        for (int j = 0; j < ATT_ROWS; j++)
          for (int k = 0; k < 48; k++)
          {
            const int lane = k / 16, kk = k % 16;
            const int x = x0 + lane * colW + goxL(lane) + kk * SPEC_PX + 1;
            const int y = goyS + j * SPEC_PY;
            drawRainCell(d, x, y, hNow[k], eNow[k], pNow[k], lane, j);
          }
        for (int c = 1; c < 3; c++) d.drawFastVLine(x0 + c * colW, dY(yTop - 1), yBot - yTop + 2, laneC[c]);
      };
      const int bx = x0, bw = x1 - x0 + 1, byT = yTop - 1, byB = yBot + 1;
      if (p1.y > byT) banded(bx, byT, bw, p1.y - byT, C_BG, body);
      banded(bx, p1.y, p1.x - bx, p1.h, C_BG, body);
      banded(p1.x + p1.w, p1.y, p2.x - (p1.x + p1.w), p1.h, C_BG, body);
      banded(p2.x + p2.w, p1.y, bx + bw - (p2.x + p2.w), p1.h, C_BG, body);
      if (byB > p1.y + p1.h) banded(bx, p1.y + p1.h, bw, byB - (p1.y + p1.h), C_BG, body);
    }
    else
    {
      for (int k = 0; k < 48; k++)
      {
        if (hNow[k] == s_rainDrawn[k] && eNow[k] == s_expDrawn[k] && pNow[k] == s_pulseDrawn[k]) continue;
        const int lane = k / 16, kk = k % 16;
        const int x = x0 + lane * colW + goxL(lane) + kk * SPEC_PX + 1;
        for (int j = 0; j < ATT_ROWS; j++)
        {
          const bool expNow = eNow[k] > 0 && j == ATT_ROWS - (int)eNow[k];
          const bool expOld = s_expDrawn[k] > 0 && j == ATT_ROWS - (int)s_expDrawn[k];
          const int y = goyS + j * SPEC_PY;
          if ((cellC(hNow[k], pNow[k], lane, j) == cellC(s_rainDrawn[k], s_pulseDrawn[k], lane, j) && expNow == expOld) || inPill(x, y)) continue;
          banded(x, y, SPEC_W, SPEC_H, C_BG, [&] { drawRainCell(out(), x, y, hNow[k], eNow[k], pNow[k], lane, j); });
        }
      }
    }
    // Drop sprite: the newest landing falls RAIN_DROP_STEP rows per tick into
    // its column (bright spark + dim trail), then merges into the pulsing cap.
    static int8_t s_dropK = -1;
    static int8_t s_dropJ = 0;
    auto dropCells = [&](int k, int j, bool on) {
      const int lane = k / 16, kk = k % 16;
      const int x = x0 + lane * colW + goxL(lane) + kk * SPEC_PX + 1;
      for (int t = 0; t < 2; t++)
      {
        const int jj = j - t;
        if (jj < 0 || jj >= ATT_ROWS) continue;
        const int y = goyS + jj * SPEC_PY;
        if (inPill(x, y)) continue;
        banded(x, y, SPEC_W, SPEC_H, C_BG, [&] {
          TFT_eSPI &d = out();
          if (on) d.fillRect(x, dY(y), SPEC_W, SPEC_H, t == 0 ? (uint16_t)0xFFFF : topC[lane]);
          else drawRainCell(d, x, y, hNow[k], eNow[k], pNow[k], lane, jj);
        });
      }
    };
    if (shotOn)
    {
      if (s_dropK >= 0) dropCells(s_dropK, s_dropJ, true); // screenshot shows the drop where it is
    }
    else
    {
      if (s_dropK >= 0 && s_rainPendShare && s_rainPend >= 0) // a share cuts in
      {
        dropCells(s_dropK, s_dropJ, false);
        s_dropK = -1;
      }
      if (s_dropK >= 0)
      {
        dropCells(s_dropK, s_dropJ, false);
        s_dropJ += RAIN_DROP_STEP;
        if (s_dropJ >= ATT_ROWS - (hNow[s_dropK] & 0x3F)) s_dropK = -1; // landed on the pile
        else dropCells(s_dropK, s_dropJ, true);
      }
      if (s_dropK < 0 && s_rainPend >= 0)
      {
        s_dropK = s_rainPend;
        s_dropJ = 0;
        s_rainPend = -1;
        s_rainPendShare = false;
        if (ATT_ROWS - (hNow[s_dropK] & 0x3F) <= 0) s_dropK = -1; // full column: nothing to fall through
        else dropCells(s_dropK, s_dropJ, true);
      }
      memcpy(s_rainDrawn, hNow, sizeof(s_rainDrawn));
      memcpy(s_expDrawn, eNow, sizeof(s_expDrawn));
      memcpy(s_pulseDrawn, pNow, sizeof(s_pulseDrawn));
    }
    }
    else
    {
    // ---- View 1: Hunt & Chase (60s Radar Sweep + Near-Miss Waterfall) ----
    // Top strip: 60s per-second max-bits radar sweep fed by unsampled 16-bit
    // prefilter candidates + TAP fallback + shares, with pool target (cyan)
    // and session/round best-diff marker (gold).
    // Bottom body: scrolling 48-column waterfall fed by TAP (<16b) + unsampled
    // 16..Tb near-miss candidates + shares, sitting right above the 0/16/32/NET axis.
    const double Tb = 32.0 + log2(poolD);
    const double Nb = 32.0 + log2(netD);
    const int S0 = yTop, S1 = yTop + HUNT_SWEEP_H;
    const int yLab = yBot - ATT_LABEL_H + 1;
    const int wfY0 = S1 + 5, wfY1 = yLab - 2;
    int wfRows = (wfY1 - wfY0 + 1 - SPEC_H) / SPEC_PY + 1;
    if (wfRows < 1) wfRows = 1;
    if (wfRows > ATT_ROWS) wfRows = ATT_ROWS;
    const int W = x1 - x0 + 1;
    const uint32_t nowSec = nowMs / 1000u;

    static float mxb[60];
    static uint8_t shf1[60];
    static float shb[60];
    getCandidateSecMax(nowSec, mxb);
    for (int i = 0; i < 60; i++) { shf1[i] = 0; shb[i] = -1.0f; }

    // Waterfall grid (static: off the caller stack)
    static uint16_t cnt[ATT_ROWS][48];
    static uint8_t shf[ATT_ROWS][16];
    memset(cnt, 0, sizeof(cnt));
    memset(shf, 0, sizeof(shf));
    const uint32_t rowEpoch = nowMs / HUNT_ROW_MS;
    auto rowOf = [&](uint32_t ms) -> int {
      const uint32_t e = ms / HUNT_ROW_MS;
      return e > rowEpoch ? -1 : (int)(rowEpoch - e);
    };
    auto clampCol = [](int k) { return k < 0 ? 0 : (k > 15 ? 15 : k); };
    const double missW = Tb > 0 ? Tb / 16.0 : 1.0;
    const double shareW = (netKnown && Nb > Tb) ? (Nb - Tb) / 16.0 : 1.0;

    // 1. Uniform TAP samples (fills <16b left half of MISS + sweep fallback)
    for (int i = 0; i < nSamp; i++)
    {
      const bool cand = samp[i].diff < 0;
      const double dv = cand ? -samp[i].diff : samp[i].diff;
      if (dv >= poolD || !(dv > 0)) continue;
      const double bits = 32.0 + log2(dv);
      const uint32_t sec = samp[i].ms / 1000u;
      if (sec <= nowSec && (nowSec - sec) < 60u)
      {
        const int sl = (int)(sec % 60u);
        if (bits > mxb[sl]) mxb[sl] = (float)bits;
      }
      if (bits < (double)CAND_BIN_MIN_BIT)
      {
        const int j = rowOf(samp[i].ms);
        if (j >= 0 && j < wfRows)
          cnt[j][clampCol((int)floor(bits / missW))]++;
      }
    }

    // 2. Unsampled 16-bit prefilter candidates (lights up 16..Tb right half of MISS!)
    const int nCand = getCandidateSamples(s_candBuf, CAND_RING_N);
    for (int i = 0; i < nCand; i++)
    {
      const double bits = (double)s_candBuf[i].bitsQ8 / 256.0;
      if (bits >= Tb) continue; // shares come from share log
      const int j = rowOf(s_candBuf[i].ms);
      if (j >= 0 && j < wfRows)
        cnt[j][clampCol((int)floor(bits / missW))]++;
    }

    // 3. Shares & blocks (sweep + SHARE/BLOCK waterfall lanes)
    {
      const uint32_t nowU = m.nowUtc;
      for (int i = 0; i < m.nShares; i++)
      {
        const ShareRec &sr = m.shares[i];
        if (!sr.utc || !nowU || sr.diff <= 0) continue;
        const uint32_t age = nowU > sr.utc ? nowU - sr.utc : 0;
        if (age >= 60u) continue;
        const double bits = 32.0 + log2(sr.diff);
        const int sl = (int)((nowSec - age) % 60u);
        shf1[sl] |= sr.accepted ? 1 : 2;
        if (bits > shb[sl]) shb[sl] = (float)bits;
        const int j = rowOf(nowMs - age * 1000u);
        if (j >= 0 && j < wfRows)
        {
          if (netKnown && sr.diff >= netD)
            cnt[j][32 + clampCol((int)floor(bits - Nb))]++;
          else
          {
            const int k = clampCol((int)floor((bits - Tb) / shareW));
            cnt[j][16 + k]++;
            shf[j][k] |= sr.accepted ? 1 : 2;
          }
        }
      }
    }

    // Radar sweep scale: 14 bits .. max(Tb + 6, 38) bits
    const double lo = 14.0, hi = (Tb + 6.0 > 38.0) ? Tb + 6.0 : 38.0;
    auto yOf = [&](double b) -> int {
      if (b < lo) b = lo;
      if (b > hi) b = hi;
      return S1 - (int)((b - lo) * (S1 - S0 - 2) / (hi - lo));
    };
    const int yT = yOf(Tb);
    const double bestD = g_blockBestDiff > 0.0 ? g_blockBestDiff : m.bestDiffRaw;
    const bool hasBest = bestD > 0.0;
    const double bestBits = hasBest ? (32.0 + log2(bestD)) : 0.0;
    const int yBest = hasBest ? yOf(bestBits) : -1;
    const uint16_t bestLineC = mix565(C_GOLD, C_BG, 70);
    auto slotX = [&](int i) { return x0 + i * W / 60; };
    auto drawSlot = [&](TFT_eSPI &d, int sl, bool cursor) {
      const int xa = slotX(sl), w = slotX(sl + 1) - xa;
      d.fillRect(xa, dY(S0), w, S1 - S0 + 1, C_BG);
      for (int x = xa; x < xa + w; x++)
      {
        if ((x & 3) < 2) d.drawPixel(x, dY(yT), C_CYAN); // pool target dotted line
        if (hasBest && (x & 3) == 0) d.drawPixel(x, dY(yBest), bestLineC); // session best marker
      }
      if (cursor)
      {
        d.drawFastVLine(xa, dY(S0), S1 - S0 + 1, mix565(C_DIM, C_BG, 160));
        return;
      }
      if (shf1[sl])
      {
        const int y = yOf(shb[sl]);
        if (shf1[sl] & 1) d.fillRect(xa, dY(y), w - 1, S1 - y + 1, (uint16_t)0x07FF);
        else d.drawRect(xa, dY(y), w - 1, S1 - y + 1, (uint16_t)0x07FF);
      }
      else if (mxb[sl] >= 0.0f)
      {
        const int y = yOf(mxb[sl]);
        double f = Tb > 16.0 ? (mxb[sl] - 16.0) / (Tb - 16.0) : 1.0;
        if (f < 0.0) f = 0.0;
        if (f > 1.0) f = 1.0;
        const uint16_t c = mix565(C_BEST, C_BG, (uint8_t)(255.0 * (1.0 - (0.35 + 0.65 * f))));
        d.fillRect(xa, dY(y), w - 1, S1 - y + 1 < 1 ? 1 : S1 - y + 1, c);
      }
    };

    // 5-step dark -> neon ramp per lane for the scrolling waterfall
    static const uint8_t kRampT[5] = {232, 175, 118, 55, 0};
    uint16_t ramp[3][5];
    for (int l = 0; l < 3; l++)
      for (int q = 0; q < 5; q++)
        ramp[l][q] = mix565(l == 1 && q < 4 ? (uint16_t)0x04DF : (l == 1 ? (uint16_t)0x07FF : laneC[l]), C_BG,
                            (l == 1 && q == 0) ? 205 : kRampT[q]);
    auto lvl = [](uint16_t n) -> int { return n == 0 ? 0 : n == 1 ? 1 : n <= 3 ? 2 : n <= 7 ? 3 : 4; };

    auto drawWaterfall = [&](TFT_eSPI &d, int rLo, int rHi, bool clearBg) {
      if (clearBg) d.fillRect(x0, dY(wfY0 - 1), W, wfY1 - wfY0 + 2, C_BG);
      for (int j = rLo; j < rHi; j++)
      {
        const int y = wfY0 + j * SPEC_PY;
        for (int k = 0; k < 48; k++)
        {
          const int lane = k / 16, kk = k % 16;
          const int x = x0 + lane * colW + goxL(lane) + kk * SPEC_PX + 1;
          const uint16_t n = cnt[j][k];
          if (lane == 1 && n)
          {
            if (shf[j][kk] & 1) d.fillRect(x, dY(y), SPEC_W, SPEC_H, (uint16_t)0x07FF);
            else
            {
              d.fillRect(x, dY(y), SPEC_W, SPEC_H, ramp[1][0]);
              d.drawRect(x, dY(y), SPEC_W, SPEC_H, (uint16_t)0x07FF);
            }
          }
          else
            d.fillRect(x, dY(y), SPEC_W, SPEC_H, ramp[lane][lvl(n)]);
        }
      }
      for (int c = 1; c < 3; c++) d.drawFastVLine(x0 + c * colW, dY(wfY0 - 1), wfY1 - wfY0 + 2, laneC[c]);
    };

    const bool fullH = s_dotsFull || shotOn;
    const bool scrollWf = fullH || rowEpoch != s_lastRowEpoch;
    if (fullH)
    {
      banded(x0, yTop - 1, W, yLab - yTop + 1, C_BG, [&] {
        TFT_eSPI &d = out();
        d.fillRect(x0, dY(yTop - 1), W, yLab - yTop + 1, C_BG);
        for (int sl = 0; sl < 60; sl++) drawSlot(d, sl, sl == (int)(nowSec % 60u));
        d.drawFastHLine(x0, dY(S1 + 2), W, mix565(C_DIM, C_BG, 180));
        drawWaterfall(d, 0, wfRows, false);
      });
    }
    else
    {
      for (int back = 2; back >= 0; back--) // two newest finished seconds + cursor
      {
        const int sl = (int)((nowSec + 60u - back) % 60u);
        const int xa = slotX(sl), w = slotX(sl + 1) - xa;
        banded(xa, S0, w, S1 - S0 + 1, C_BG, [&] { drawSlot(out(), sl, back == 0); });
      }
      if (scrollWf)
        banded(x0, wfY0 - 1, W, wfY1 - wfY0 + 2, C_BG, [&] { drawWaterfall(out(), 0, wfRows, true); });
      else
        banded(x0, wfY0, W, SPEC_H, C_BG, [&] { drawWaterfall(out(), 0, 1, false); });
    }
    if (!shotOn)
      s_lastRowEpoch = rowEpoch;
    }
    if (!shotOn)
      s_dotsFull = false;
    done(W_ATT_DOTS, kd);
  }

  // ================= divider pills (live target bits; tiny, only on change) =================
  // Each pill names the leading-zero bits its line stands for:
  //  cyan = share target   32 + log2(pool diff)    (pool diff 1 -> 32)
  //  gold = block target   32 + log2(network diff) (BTC ~1.4e14 -> 79)
  // Bits per column differ between lanes (MISS Tb/16, SHARE (Nb-Tb)/16), so the
  // lines' positions alone can't say this; the old 60 s window counts read as
  // "00" / "000" and looked like a 0-bit target.
  const int tBits = (int)floor(32.0 + log2(poolD));
  const int nBits = netKnown ? (int)floor(32.0 + log2(netD)) : -1;
  char kp[32];
  snprintf(kp, sizeof(kp), "p|%d|%d|%u", tBits, nBits, (unsigned)g_mineChartMode);
  if (g_mineChartMode == 0 && need(W_ATT_PILLS, kp))
  {
    for (int c = 1; c < 3; c++)
    {
      const Rect pr = pillRect(c);
      char num[8];
      const int b = c == 1 ? tBits : nBits;
      if (b < 0) snprintf(num, sizeof(num), "--"); // network target not known yet (no job)
      else snprintf(num, sizeof(num), "%db", b > 999 ? 999 : b);
      banded(pr.x, pr.y, pr.w, pr.h, C_BG, [&] {
        TFT_eSPI &d = out();
        const int divX = x0 + c * colW;
        // the target line keeps running through the pill mask area
        d.drawFastVLine(divX, dY(pr.y), pr.h, laneC[c]);
        const uint16_t fill = c == 1 ? (uint16_t)0x07FF : laneC[c]; // solid neon pill (bright cyan / gold)
        const uint16_t ink = 0x0000;                                // dark label
        const int cx = divX - pillW / 2;
        const int cy = pr.y + (pr.h - pillH) / 2;
        // 1 px black collar around the pill so it reads cleanly over the divider
        d.fillRect(cx - 1, dY(cy - 1), pillW + 2, pillH + 2, C_BG);
        d.fillRoundRect(cx, dY(cy), pillW, pillH, 3, fill);
        const unsigned pfs = 8;
        const FT_BBox bb = render.calculateBoundingBox(0, 0, pfs, Align::TopLeft, Layout::Horizontal, num);
        const int tx = cx + (pillW - (int)(bb.xMax - bb.xMin)) / 2 - (int)bb.xMin;
        const int ty = cy + (pillH - (int)(bb.yMax - bb.yMin)) / 2 - (int)bb.yMin;
        text(d, num, tx, dY(ty), pfs, ink, fill, Align::TopLeft);
      });
    }
    done(W_ATT_PILLS, kp);
  }

  // ================= bins layer =================
  const AttemptCounters ac = getAttemptCounters();
  char kb[64];
  snprintf(kb, sizeof(kb), "b|%lu|%lu|%lu|%lu|%s", (unsigned long)ac.found, (unsigned long)ac.accepted,
           (unsigned long)ac.blocks, (unsigned long)(nowMs / ATT_MISS_BIN_MIN_MS), m.coin);
  if (need(W_ATT_BINS, kb))
  {
    banded(r.x, cratesTop - 3, r.w, cratesH + 5, C_BG, [&] {
      TFT_eSPI &d = out();
      d.fillRect(r.x, dY(cratesTop - 3), r.w, cratesH + 5, C_BG);
      const int gap = 8;
      const int cw = (r.w - 4 * gap) / 3;
      const int cy0 = cratesTop;
      const int ch = cratesH;
      char vb[3][16];
      fmtCompact(ac.missSession, vb[0], sizeof(vb[0]));
      fmtCompact((double)ac.found, vb[1], sizeof(vb[1]));
      fmtCompact((double)ac.blocks, vb[2], sizeof(vb[2]));
      struct Crate { uint16_t col; const char *label; const char *val; char icon; };
      Crate cr[3] = {
        { C_BEST, "MISS",  vb[0], 'x' },
        { C_CYAN, "SHARE", vb[1], 'v' },
        { C_GOLD, "BLOCK", vb[2], 't' },
      };
      for (int c = 0; c < 3; c++)
      {
        const int cx = r.x + gap + c * (cw + gap);
        const uint16_t col = cr[c].col;
        const int mid = cx + cw / 2;
        // flat outlined crate, a small funnel from its lane, big count only
        // (the lane names are already in the header band right above)
        d.fillRoundRect(cx, dY(cy0), cw, ch, 4, mix565(c == 1 ? 0x04DF : col, C_BG, 222));
        d.drawRoundRect(cx, dY(cy0), cw, ch, 4, col);
        d.fillTriangle(mid - 6, dY(cy0 - 3), mid + 6, dY(cy0 - 3), mid, dY(cy0 + 3), col);
        const uint16_t crBg = mix565(c == 1 ? 0x04DF : col, C_BG, 222);
        const bool showAcc = c == 1 && ac.accepted != ac.found;
        unsigned vs = 20;
        while (vs > 10 && textW(cr[c].val, vs) > cw - 8) vs--;
        text(d, cr[c].val, mid, dY(cy0 + 9), vs, col, crBg, Align::TopCenter); // glyph ~cy0+16..+29: centred
        if (c == 2 && m.coin[0])
        {
          // BLOCK = blocks found on the ACTIVE pool (per-pool NVS stats, so per
          // coin): tag the coin so a 0 on POL never reads as a BTC total.
          text(d, m.coin, cx + cw - 4, dY(cy0 + 6), 8, mix565(col, C_BG, 20), crBg, Align::TopRight);
        }
        if (showAcc)
        {
          char ab[20], an[12];
          fmtCompact((double)ac.accepted, an, sizeof(an));
          snprintf(ab, sizeof(ab), "acc %s", an);
          text(d, ab, cx + cw - 4, dY(cy0 + 6), 8, mix565(col, C_BG, 80), crBg, Align::TopRight);
        }
      }
    });
    done(W_ATT_BINS, kb);
  }
}

// Landscape right column card 2: Guesses
static void drawGuessesLandscape(const Rect &r, const MineV &m)
{
  String k = "gl|" + m.guesses;
  if (!need(W_MP_GSS, k))
    return;
  banded(r.x, r.y, r.w, r.h, C_BG, [&] {
    TFT_eSPI &d = out();
    d.fillRect(r.x, dY(r.y), r.w, r.h, C_BG);
    const int cx = r.x + r.w / 2;
    text(d, m.guesses.c_str(), cx, dY(r.y + 5), 18, C_GUESS, C_BG, Align::TopCenter);
    text(d, "GUESSES (ROUND)", cx, dY(r.y + 28), 10, C_DIM, C_BG, Align::TopCenter);
  });
  done(W_MP_GSS, k);
}

// Landscape right column card 3: Last Block Race & Odds
static void drawRaceLandscape(const Rect &r, const MineV &m)
{
  const bool netKnown = m.netDiffRaw > 0;
  const float kh = hrAvgHeld > 0.0f ? hrAvgHeld / 10.0f : m.kh;
  String waitV, waitU;
  fmtWait((netKnown && kh > 0) ? m.netDiffRaw * 4294967296.0 / (kh * 1000.0) : 0, waitV, waitU);
  const double wh = worldHs();
  String odds = (wh > 0 && kh > 0) ? ("1 in " + fmtCount(wh / (kh * 1000.0))) : String("--");

  char blkEvery[24];
  uint32_t t = blockTargetSecs();
  if (t % 60 == 0) snprintf(blkEvery, sizeof(blkEvery), "1 per %u min", (unsigned)(t / 60));
  else snprintf(blkEvery, sizeof(blkEvery), "1 per %u s", (unsigned)t);

  char k[96];
  snprintf(k, sizeof(k), "rl|%lu|%s|%s", (unsigned long)m.blockSec, m.tries.c_str(), waitV.c_str());
  if (!need(W_T2, k))
    return;

  banded(r.x, r.y, r.w, r.h, C_BG, [&] {
    TFT_eSPI &d = out();
    d.fillRect(r.x, dY(r.y), r.w, r.h, C_BG);
    const int x0 = r.x + 4;
    const int y0 = r.y;
    drawBlockIcon(d, x0, dY(y0 + 5), C_DIM);
    text(d, "LAST BLOCK", x0 + 18, dY(y0 + 4), 10, C_DIM, C_BG);
    text(d, fmtAgo(m.blockSec).c_str(), x0 + 18, dY(y0 + 17), 13, C_TEXT, C_BG);
    char tr[32];
    snprintf(tr, sizeof(tr), "you: %s", m.tries.c_str());
    text(d, tr, x0, dY(y0 + 35), 10, C_GUESS, C_BG);
    text(d, blkEvery, x0, dY(y0 + 48), 10, C_DIM, C_BG);
    d.drawFastHLine(x0, dY(y0 + 60), r.w - 8, C_EDGE);
    String wstr = "WAIT " + waitV + (waitU.length() ? " " + waitU : "");
    text(d, wstr.c_str(), x0, dY(y0 + 64), 10, C_TEXT, C_BG);
    String ostr = "ODDS " + odds;
    text(d, ostr.c_str(), x0, dY(y0 + 77), 10, C_METER, C_BG);
  });
  done(W_T2, k);
}

static void paintMine(const MineV &m)
{
  {
    HdrV h = m.hdr;
    h.screen = SCR_MINE;
    drawHeader(h);
  }
  const bool P = isPortrait();
  // Hero inside the ring: what the number is / value / unit in words.
  // In the dome of the half circle; the box ends 2 px above the centre line
  // and its top corners stay inside the inner ring (r 73 / 66).
  const int hw = P ? 78 : 80, hh = P ? 52 : 48;
  String k = m.hash + "|" + (P ? "P" : "L");
  if (need(W_HERO, k) && wBegin(hw, hh, C_BG))
  {
    int c = hw / 2;
    unsigned sz = P ? 36 : 32;
    while (sz > 20 && textW(m.hash.c_str(), sz) > hw - 2) sz--;
    text(wgt, m.hash.c_str(), c, 0, sz, C_TEXT, C_BG, Align::TopCenter);
    text(wgt, "KH/s", c, hh - 13, 12, C_METER, C_BG, Align::TopCenter);
    wEnd(G_CX - c, G_CY - hh - 2);
    done(W_HERO, k);
    // the hero's box corners overlap a few job-ring cells: repaint just those
    if (jobRingOvlP != (P ? 1 : 0))
    {
      jobRingOverlap = jobRingCellsIn(G_CX - c, G_CY - hh - 2, hw, hh);
      jobRingOvlP = P ? 1 : 0;
    }
    for (int i = 0; i < JOB_RING_N; i++)
      if (jobRingOverlap & (1u << i)) jobLvl[i] = 0xFF;
    jobRingDirty = true;
  }
  jobRingDraw(out());
  hexRingDraw(m.bestHex);
  const MinePanelG g = minePanelG();
  if (g.top.w > 0)
    drawClosestTry(g.top, m);
  if (g.spd.w > 0)
    drawSpeedPanel(g.spd, m.kh, m.rA, m.rACol, m.rA.length() ? String("") : m.rB, m.rBCol);
  if (P)
    drawUnifiedPortrait(g.shares, m); // skip the legacy landscape chart's stack frame
  else
    drawSharesFigure(g.shares, m);
  if (!P)
  {
    if (g.gss.w > 0)
      drawGuessesLandscape(g.gss, m);
    drawRaceLandscape(g.race, m);
  }
}

static void fillMine(MineV &m, const String &rate, uint32_t sharesN, uint32_t blockSec = 0, double blockHashes = 0)
{
  (void)sharesN;
  m.hash = rate;
  m.kh = rate.toFloat();
  m.netDiffRaw = g_networkDifficulty;
  m.bestDiffRaw = getBestDiff();
  m.blockSec = blockSec;
  m.tries = fmtCount(blockHashes > 0 ? blockHashes : (double)g_currentBlockHashes);
  m.nShares = getShareHistory(m.shares, SHARE_HIST_N);
  m.seq = getShareHistorySeq();
  m.poolDiff = getPoolDifficulty();
  {
    char key[64];
    const char *c = "BTC";
    getActivePool(key, sizeof(key), &c);
    strncpy(m.coin, c, sizeof(m.coin) - 1);
  }
  time_t u = 0;
  m.nowUtc = (getUtcTime(u, false) && u > 1600000000) ? (uint32_t)u : 0;
  // proofs the pool checked: accepted / refused
  MinerStatus ms = getMinerStatus();
  m.okBad = String(ms.accepted) + " / " + String(ms.rejected);
  m.okCol = ms.rejected > 0 ? C_WARN : C_TEXT;
  // how the pool works: it keeps handing out fresh puzzles (jobs)
  String st;
  uint16_t sc;
  poolState(st, sc);
  const long age = lastJobAgeSec();
  if (st == "ONLINE" && age >= 0)
  {
    m.jobLabel = "NEW PUZZLE";
    m.job = fmtAgo((uint32_t)age);
    m.jobIcon = 6;
    m.jobCol = C_TEXT;
    m.jobICol = age < 3 ? C_METER : C_DIM; // piece fills orange for a moment when a job lands
  }
  else if (st == "REFUSED")
  {
    char perr[48];
    getPoolError(perr, sizeof(perr));
    const char *mm = strstr(perr, ": ");
    const bool wallet = poolAuthorized() == 0;
    m.jobLabel = wallet ? "WALLET REFUSED" : "REFUSED";
    m.job = perr[0] ? String(mm ? mm + 2 : perr).substring(0, 14) : String("CHECK BTC ADDR");
    m.jobIcon = 3;
    m.jobCol = m.jobICol = C_BAD;
  }
  else
  {
    m.jobLabel = "POOL";
    m.job = st == "ONLINE" ? String("LINKING...") : st + (st == "LINKING" ? "..." : "");
    m.jobIcon = 3;
    m.jobCol = m.jobICol = (sc == C_GOOD ? C_WARN : sc);
  }
  m.every = fmtEvery(getPoolDifficulty(), m.kh);
  m.flash = millis() < shareFlashUntil;
  m.guesses = fmtCount((double)g_currentBlockHashes);
  // this network round (since the last block anywhere)
  const bool P = isPortrait();
  char wb[24];
  if (g_lastWinnerDiff > 0) fmtDiff(g_lastWinnerDiff, wb, sizeof(wb));
  else snprintf(wb, sizeof(wb), "--");
  const String w = wb;
  const uint32_t nb = g_newBlockMs;
  if (nb && (millis() - nb) < 5000UL)
  { // a block was just found: the small lines become the news
    m.rA = "NEW #" + commas(String((unsigned long)g_lastWinnerHeight)); // network block, short = bigger
    m.rACol = C_GOOD;
    m.rB = "ZEROS RESET";
    m.rBCol = C_TEXT;
    m.rC = "";
  }
  else
  {
    // guesses this round now live in the bottom panel (same teal); the dial
    // center keeps only the speed so the number is not shown twice
    m.rA = "";
    m.rACol = C_GUESS;
    // a long round: the inner ring stays full; say how many typical blocks' worth
    const float rr = roundRatio(m.kh);
    if (rr >= 1.05f)
    {
      char ob[24];
      snprintf(ob, sizeof(ob), "%.1fx AVG ROUND", rr); // guesses this round vs a typical round
      m.rB = ob;
    }
    else
      m.rB = "";
    m.rBCol = C_GUESS;
    m.rC = "";
  }
  {
    uint8_t bh[32];
    m.bestHex = "";
    if (getRoundBestHash(bh))
    {
      char hx[21];
      for (int i = 0; i < 10; i++) snprintf(hx + 2 * i, 3, "%02x", bh[i]);
      m.bestHex = hx;
    }
    m.winZ = 0;
    while (m.winZ < 64 && g_lastWinnerHashHex[m.winZ] == '0') m.winZ++;
  }
}


#if CYD_WORLD_SCREEN
// =========================================================== WORLD screen ==
// You vs everyone (computed locally from the difficulty, never "waiting"),
// the puzzle, the chain height and halving, price/fee only when the fetch
// works (otherwise one honest line), and housekeeping in the strip.

struct WorldV
{
  HdrV hdr;
  double worldHs = 0;
  float kh = 0;
  String diff, height, eta, price, why, uptime, temp, blocks;
  long heightRaw = 0, remaining = 0;
  int pct = 0, fee = 0;
  uint16_t tempCol = 0;
};

struct WorldGeo
{
  Rect hero, c0, c1, halv, line;
};

static WorldGeo worldGeo()
{
  if (isPortrait())
    return {{6, 30, 228, 80}, {6, 114, 112, 44}, {122, 114, 112, 44}, {6, 162, 228, 86}, {6, 252, 228, 29}};
  return {{8, 30, 304, 56}, {8, 90, 150, 40}, {162, 90, 150, 40}, {8, 134, 304, 46}, {8, 183, 304, 16}};
}

static void chromeWorld(TFT_eSPI &d)
{
  const WorldGeo g = worldGeo();
  panel(d, g.hero.x, g.hero.y, g.hero.w, g.hero.h, 8, C_PANEL, C_EDGE, C_BG);
  panel(d, g.halv.x, g.halv.y, g.halv.w, g.halv.h, 8, C_PANEL, C_EDGE, C_BG);
  if (isPortrait())
    panel(d, g.line.x, g.line.y, g.line.w, g.line.h, 6, C_PANEL, C_EDGE, C_BG);
  chromeStrip3(d);
}

static void fillWorld(WorldV &w, float kh, const String &priceStr, int fee)
{
  const CoinProfile &coin = getActiveCoinProfile();
  w.kh = kh;
  w.worldHs = worldHs();
  w.diff = g_networkDifficulty > 0 ? formatNetworkDifficulty(g_networkDifficulty, true) : String("--");
  w.heightRaw = getBlockHeightValue();
  w.height = w.heightRaw > 0 ? ("#" + commas(String(w.heightRaw))) : String("--");
  if (w.heightRaw > 0)
  {
    const long hi = coin.halvingInterval;
    w.remaining = ((w.heightRaw / hi) + 1) * hi - w.heightRaw;
    w.pct = (int)((hi - w.remaining) * 100 / hi);
    w.eta = halvingEtaStr(w.remaining);
  }
  w.price = getBTCpriceValue() > 0 ? fmtPrice(priceStr) : String("--");
  w.fee = fee;
  w.why = getMarketError();
  w.uptime = uptimeNow();
  float tC = temperatureRead();
  w.temp = String((int)roundf(tC * 1.8f + 32.0f)) + "F";
  w.tempCol = tC >= 70 ? C_WARN : C_TEXT;
  w.blocks = String(valids);
}

static void paintWorld(const WorldV &w)
{
  {
    HdrV h = w.hdr;
    h.screen = SCR_WORLD;
    drawHeader(h);
  }
  const bool P = isPortrait();
  const WorldGeo g = worldGeo();
  const CoinProfile &coin = getActiveCoinProfile();

  // ---- Hero: you vs the world --------------------------------------------
  String ratio = (w.worldHs > 0 && w.kh > 0) ? ("1 in " + fmtCount(w.worldHs / (w.kh * 1000.0))) : String("--");
  char you[24], world[32];
  snprintf(you, sizeof(you), "you %.0f KH/s", w.kh);
  snprintf(world, sizeof(world), "all %s", w.worldHs > 0 ? formatNetworkHashrate(w.worldHs, true).c_str() : "--");
  String hk = ratio + "|" + you + "|" + world + (P ? "P" : "L");
  if (need(W_PRICE, hk))
  {
    const Rect r = g.hero;
    banded(r.x + 2, r.y + 2, r.w - 4, r.h - 4, C_PANEL, [&] {
      TFT_eSPI &d = out();
      d.fillRect(r.x + 2, dY(r.y + 2), r.w - 4, r.h - 4, C_PANEL);
      const int x0 = r.x + 8, x1 = r.x + r.w - 8;
      text(d, "YOUR SHARE OF ALL GUESSES", x0, dY(r.y + 4), 9, C_DIM, C_PANEL);
      text(d, ratio.c_str(), x0, dY(r.y + 15), P ? 22 : 20, C_METER, C_PANEL);
      text(d, you, x1, dY(r.y + (P ? 17 : 15)), 11, C_TEXT, C_PANEL, Align::TopRight);
      text(d, world, x1, dY(r.y + (P ? 31 : 28)), 11, C_DIM, C_PANEL, Align::TopRight);
      // the picture: everyone's guessing is the long bar; you are the dot
      const int by = r.y + (P ? 52 : 43), bh = P ? 10 : 8;
      const int bx = P ? x0 : x0 + 30;
      d.fillRoundRect(bx, dY(by), x1 - bx, bh, bh / 2, C_EDGE);
      d.fillCircle(bx + 1, dY(by + bh / 2), 2, C_METER);
      if (P)
      {
        text(d, "you", x0, dY(by + bh + 3), 9, C_METER, C_PANEL);
        caption(d, "everyone mining", x1, dY(by + bh + 3), 120, Align::TopRight);
      }
      else
        text(d, "you", x0, dY(by - 1), 9, C_METER, C_PANEL);
    });
    done(W_PRICE, hk);
  }

  // ---- Puzzle + chain --------------------------------------------------------
  drawStatCard(W_M0, g.c0.x, g.c0.y, g.c0.w, g.c0.h, "DIFFICULTY", w.diff.c_str(), "puzzle hardness", w.diff != "--");
  drawStatCard(W_M1, g.c1.x, g.c1.y, g.c1.w, g.c1.h, "BLOCK HEIGHT", w.height.c_str(), "blocks so far", w.heightRaw > 0);

  // ---- Halving + reward ------------------------------------------------------
  char kb[80];
  snprintf(kb, sizeof(kb), "%d|%ld|%s|%ld|%d", w.pct, w.remaining, w.eta.c_str(), w.heightRaw, P ? 1 : 0);
  if (need(W_HALV, kb))
  {
    const Rect r = g.halv;
    banded(r.x + 2, r.y + 2, r.w - 4, r.h - 4, C_PANEL, [&] {
      TFT_eSPI &d = out();
      d.fillRect(r.x + 2, dY(r.y + 2), r.w - 4, r.h - 4, C_PANEL);
      const bool known = w.heightRaw > 0;
      char pc[8];
      if (known) snprintf(pc, sizeof(pc), "%d%%", w.pct);
      else snprintf(pc, sizeof(pc), "--");
      int era = known ? (int)(w.heightRaw / coin.halvingInterval) : 4;
      float now = coin.initialSubsidy / (float)(1UL << era);
      String r0 = fmtReward(now), r1 = fmtReward(now / 2) + " " + coin.ticker;
      String rem = known ? commas(String(w.remaining)) + " blocks to go" : String("--");
      const int bx = r.x + 8, bw = r.w - 16, y0 = r.y;
      if (P)
      {
        text(d, "NEXT HALVING", bx, dY(y0 + 4), 10, C_DIM, C_PANEL);
        text(d, pc, bx + bw, dY(y0 + 2), 15, C_METER, C_PANEL, Align::TopRight);
        d.fillRoundRect(bx, dY(y0 + 21), bw, 8, 4, C_TRACK);
        int fw = (bw * w.pct) / 100;
        if (known && fw > 0) d.fillRoundRect(bx, dY(y0 + 21), fw, 8, 4, C_METER);
        text(d, rem.c_str(), bx, dY(y0 + 33), 11, C_TEXT, C_PANEL);
        if (w.eta.length()) text(d, w.eta.c_str(), bx + bw, dY(y0 + 33), 11, C_DIM, C_PANEL, Align::TopRight);
        text(d, "REWARD PER BLOCK", bx, dY(y0 + 54), 9, C_DIM, C_PANEL);
        drawRewardRightD(d, bx + bw, y0 + 52, 12, r0, r1);
        char hc[48];
        snprintf(hc, sizeof(hc), "halves every %s blocks", commas(String(coin.halvingInterval)).c_str());
        caption(d, hc, bx, dY(y0 + 69), bw);
      }
      else
      {
        text(d, "NEXT HALVING", bx, dY(y0 + 3), 10, C_DIM, C_PANEL);
        text(d, pc, bx + textW("NEXT HALVING", 10) + 8, dY(y0 + 1), 13, C_METER, C_PANEL);
        drawRewardRightD(d, bx + bw, y0 + 2, 11, r0, r1);
        d.fillRoundRect(bx, dY(y0 + 18), bw, 7, 3, C_TRACK);
        int fw = (bw * w.pct) / 100;
        if (known && fw > 0) d.fillRoundRect(bx, dY(y0 + 18), fw, 7, 3, C_METER);
        text(d, rem.c_str(), bx, dY(y0 + 29), 10, C_TEXT, C_PANEL);
        if (w.eta.length()) text(d, w.eta.c_str(), bx + bw, dY(y0 + 29), 10, C_DIM, C_PANEL, Align::TopRight);
      }
    });
    done(W_HALV, kb);
  }

  // ---- Price / fee: only when the fetch works, else one honest line ---------
  const bool havePrice = w.price != "--";
  String cur = currencyFor(Settings.Currency).code;
  cur.toUpperCase();
  char lk[96];
  snprintf(lk, sizeof(lk), "%s|%d|%s|%d", w.price.c_str(), w.fee, w.why.c_str(), P ? 1 : 0);
  if (need(W_M2, lk))
  {
    const Rect r = g.line;
    const uint16_t bg = P ? C_PANEL : C_BG;
    const int lw = P ? r.w - 4 : r.w, lh = P ? r.h - 4 : r.h;
    if (wBegin(lw, lh, bg))
    {
      const int ty = (lh - 12) / 2;
      if (havePrice)
      {
        String l = String("1 ") + coin.ticker + " = " + w.price;
        text(wgt, l.c_str(), 6, ty, 12, C_TEXT, bg);
        if (w.fee > 0)
        {
          char f[32];
          snprintf(f, sizeof(f), "fee %d %s", w.fee, coin.feeUnit);
          text(wgt, f, lw - 6, ty + 1, 11, C_DIM, bg, Align::TopRight);
        }
      }
      else
      {
        String l = String("price: ") + (w.why.length() ? w.why : String("updating..."));
        caption(wgt, l.c_str(), lw / 2, ty + 1, lw - 8, Align::TopCenter, bg);
      }
      wEnd(P ? r.x + 2 : r.x, P ? r.y + 2 : r.y);
      done(W_M2, lk);
    }
  }

  // ---- Housekeeping strip ----------------------------------------------------
  stripCell(0, 1, "RUNNING", w.uptime.c_str(), C_TEXT, C_DIM);
  stripCell(1, 2, "CHIP TEMP", w.temp.c_str(), w.tempCol, w.tempCol == C_TEXT ? C_METER : w.tempCol);
  stripCell(2, 0, "WINS", w.blocks.c_str(), w.blocks != "0" ? C_GOLD : C_TEXT, C_GOLD);
}
#endif // CYD_WORLD_SCREEN

// ------------------------------------------------------ boot / setup pages --

static void paintLoading(TFT_eSPI &d)
{
  clearScreen(d);
  const int cx = isPortrait() ? 120 : 160;
  const int cy = isPortrait() ? 110 : 92;
  const int r = 50, ri = 41, n = 24;
  for (int i = 0; i < n; i++)
  {
    int a0 = i * 15;
    d.drawArc(cx, dY(cy), r, ri, a0, a0 + 11, C_METER, C_BG, true);
  }
  text(d, "#", cx, dY(cy - 27), 54, C_TEXT, C_BG, Align::TopCenter);
  unsigned bsz = 26;
  while (bsz > 18 && textW("AARON MINER", bsz) > (isPortrait() ? 224 : 300))
    bsz--;
  int wn = textW("AARON MINER", bsz);
  int x0 = cx - wn / 2;
  int textY = isPortrait() ? 180 : 152;
  text(d, "AARON MINER", x0, dY(textY), bsz, C_TEXT, C_BG);
  text(d, CURRENT_VERSION, cx, dY(textY + 38), 14, C_GOLD, C_BG, Align::TopCenter);
  text(d, "STARTING UP", cx, dY(textY + 58), 11, C_DIM, C_BG, Align::TopCenter);
}

static void paintSetup(TFT_eSPI &d)
{
  clearScreen(d);
  text(d, "SETUP MODE", 16, dY(12), 22, C_TEXT, C_BG);
  text(d, "On your phone:", 16, dY(40), 11, C_DIM, C_BG);

  String ap = readCustomAPName();
  if (ap.length() == 0)
    ap = DEFAULT_SSID;
  const char *lab[3] = {"JOIN WI-FI", "PASSWORD", "THEN OPEN"};
  const char *val[3] = {ap.c_str(), DEFAULT_WIFIPW, "http://192.168.4.1"};
  int pw = isPortrait() ? 224 : 304;
  for (int i = 0; i < 3; i++)
  {
    int y = 66 + i * 50;
    panel(d, 8, y, pw, 44, 0, C_PANEL, C_EDGE, C_BG);
    char n[4];
    snprintf(n, sizeof(n), "0%d", i + 1);
    text(d, n, 16, dY(y + 13), 14, C_METER, C_PANEL);
    text(d, lab[i], 46, dY(y + 6), 8, C_DIM, C_PANEL);
    text(d, val[i], 46, dY(y + 18), isPortrait() ? 13 : 15, C_TEXT, C_PANEL);
  }
  text(d, "Saved on the device", isPortrait() ? 120 : 160, dY(isPortrait() ? 230 : 222), 10, C_DIM, C_BG, Align::TopCenter);
}

// ---------------------------------------------------------------- chrome --

static void paintChrome(TFT_eSPI &d, int scr)
{
  clearScreen(d);
#if CYD_WORLD_SCREEN
  if (scr == SCR_WORLD)
    chromeWorld(d);
  else
#endif
    chromeMine(d);
}

static void ensureChrome(int scr)
{
  if (!shotOn && uiScreen == scr)
    return;
  if (!shotOn)
  {
    uiScreen = scr;
    resetWidgets();
  }
  paintChrome(out(), scr);
}


static void repaintCached(int scr);

static void setAccent(int idx)
{
  (void)idx;
  accentIdx = 0;
  cAcc = C_METER;
  cAlt = C_METER;
}

static HdrV liveHeader(const String &time);

// Last view painted per screen, so a page change can repaint instantly
// instead of waiting for the next (possibly network-blocked) data tick.
static MineV lastMine;
static bool haveMine = false;
static uint32_t lastMineMs = 0; // millis() when lastMine was filled

static void repaintCached(int scr)
{
  if (scr == SCR_MINE && haveMine)
    paintMine(lastMine);
#if CYD_WORLD_SCREEN
  else if (scr == SCR_WORLD)
  {
    WorldV w;
    w.hdr = liveHeader(getTime());
    fillWorld(w, lastKh, String(bitcoin_price), gData.halfHourFee);
    paintWorld(w);
  }
#endif
}

void esp32_2432S028R_SetTheme(int idx)
{
  if (idx < 0 || idx >= THEME_COUNT)
    idx = 0;
  currentThemeIdx = idx;
  Settings.displayTheme = idx;
  const ThemePalette &p = THEMES[idx];
  C_BG = p.bg;
  C_PANEL = p.panel;
  C_EDGE = p.edge;
  C_TRACK = p.track;
  C_TEXT = p.text;
  C_DIM = p.dim;
  C_GOOD = p.good;
  C_WARN = p.warn;
  C_BAD = p.bad;
  C_GOLD = p.gold;
  C_METER = p.meter;
  cAcc = p.meter;
  cAlt = p.meter;

  if (uiLive && !g_onb && !g_hudVisible)
  {
    std::lock_guard<std::mutex> lock(g_displayMutex); // called from the web task
    int s = currentDisplayDriver->current_cyclic_screen;
    uiScreen = -1;
    resetWidgets();
    clearScreen(out());
    ensureChrome(s);
    repaintCached(s);
  }
}

int esp32_2432S028R_GetTheme()
{
  return currentThemeIdx;
}

// Colour polarity. Settings.invertColors is the exact argument handed to
// tft.invertDisplay() -- no hidden XOR with the TFT_INVERSION_ON build flag.
// (TFT_eSPI sends INVON once inside tft.init() when that flag is set; the
// explicit invertDisplay() call right after always overrides it.)
static void applyPanelInvert(bool inv)
{
  invertColors = inv;
  tft.invertDisplay(inv);
  Serial.printf("CYD colors: Settings.invertColors=%d calibrated=%d -> tft.invertDisplay(%d)\n",
                (int)Settings.invertColors, (int)Settings.colorCalibrated, (int)inv);
}

void esp32_2432S028R_SetInvert(bool inv)
{
  Settings.invertColors = inv;
  applyPanelInvert(inv);
}

// ------------------------------------------------------- saved UI choices --
// Last-viewed page lives in its own NVS namespace (the
// pool/wallet/brightness/invert/flip settings are in the main config file).

#define UI_PREFS_NS "cyd_ui"

static int savedPage = 0;
static int restorePage = 0; // applied on the first data tick (the monitor resets the page to 0 at start)

static void loadUiPrefs()
{
  Preferences p;
  if (!p.begin(UI_PREFS_NS, true))
    return; // namespace not created yet: defaults
  int page;
  if (p.isKey("page3"))
    page = p.getUChar("page3", 0);
  else
  { // v2.0.0 had 4 pages: 0 mining, 1 market, 2 clock, 3 architecture
    static const uint8_t map4[4] = {SCR_MINE, SCR_MINE, SCR_MINE, SCR_MINE};
    int old = p.getUChar("page", 0);
    page = (old >= 0 && old < 4) ? map4[old] : SCR_MINE;
  }
  {
    const int cm = p.getUChar("chart", 0); // last Mine chart view (debounced save)
    g_mineChartMode = (uint8_t)(cm >= 0 && cm < MINE_CHART_N ? cm : 0);
    s_chartSaved = g_mineChartMode;
  }
  p.end();
  if (page < 0 || page >= SCR_COUNT)
    page = SCR_MINE;
  accentIdx = 0;
  cAcc = C_METER;
  cAlt = C_METER;
  savedPage = restorePage = page;
}

static void saveUiPrefs()
{
  int page = currentDisplayDriver->current_cyclic_screen;
  if (page == savedPage)
    return;
  Preferences p;
  if (p.begin(UI_PREFS_NS, false))
  {
    p.putUChar("page3", page);
    p.end();
  }
  savedPage = page;
}

// -------------------------------------------------------------- live data --

static void dropDisplayLockForFetch()
{
  if (s_displayLock && s_displayLock->owns_lock())
    s_displayLock->unlock();
}
static void restoreDisplayLockAfterFetch()
{
  if (s_displayLock && !s_displayLock->owns_lock())
    s_displayLock->lock();
}

static void refreshPool()
{
  // Screen off: nobody sees the pool stats, and each fetch is an HTTPS request
  // that pauses the HW miner. The last values stay; the next draw with the
  // screen on fetches again if they are older than UPDATE_POOL_min.
  if (!screenLit())
    return;
  if (Settings.PoolAddress != "tn.vkbit.com")
  {
    // Same heap loan as the market fetches: the pool-stats TLS handshake needs
    // ~40 KB, and with the widget sprite resident the heap bottomed out near
    // 0 (crashes at 48-192 B free). Lend the sprite only when a fetch is due.
    const bool soon = poolFetchSoon();
    const bool lend = wgtReady && soon;
    if (lend)
    {
      wgt.deleteSprite();
      wgtReady = false;
    }
    if (soon)
    {
      g_tlsLoan = true;
      dropDisplayLockForFetch();
    }
    pData = getPoolData(); // throttled internally (UPDATE_POOL_min)
    if (soon)
    {
      restoreDisplayLockAfterFetch();
      g_tlsLoan = false;
    }
    if (lend)
      ensureWgtReady();
  }
  else
  {
    pData.bestDifficulty = "TESTNET";
    pData.workersHash = "TESTNET";
    pData.workersCount = 1;
    mPoolUpdate = millis();
  }
}

static HdrV liveHeader(const String &time)
{
  HdrV h;
  h.time = time;
  String t = (time.length() && time != "--") ? time : getTime();
  h.time12 = fmt12HourTime(t);
  h.blocks = String(valids);
  h.fallback = g_usingFallback;
  {
    char pk[64];
    const char *coin = nullptr;
    getActivePool(pk, sizeof(pk), &coin);
    h.coin = coin ? coin : "";
    char *colon = strrchr(pk, ':');
    if (colon) *colon = 0;
    h.poolHost = pk;
    // The mempool.space fallback height is Bitcoin's: on an alt coin show "--"
    // until the pool's own job (coinbase) height arrives.
    const bool btc = h.coin == "BTC";
    uint32_t bh = btc ? getBlockHeightValue() : getJobHeightValue();
    h.netHeight = bh > 0 ? String(bh) : String("--");
    uint32_t lj = g_lastJobMs;
    if (lj > 0) { uint32_t age = (millis() - lj) / 1000; h.job = String(age) + "s"; }
    else h.job = "--";
  }
  h.ip = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String();
  h.bars = wifiBars();
  h.status = uiStatus();
  h.screen = shotOn ? g_shotTargetScr : (currentDisplayDriver ? currentDisplayDriver->current_cyclic_screen : 0);
  return h;
}

static void logShare(const String &shares, const String &khashes, const String &rate)
{
  extern volatile bool g_serialMuted;
  if (g_serialMuted) return;
  // Parsed by the bench scripts (see project notes) -- keep the format.
  Serial.printf(">>> Completed %s share(s), %s Khashes, avg. hashrate %s KH/s\n",
                shares.c_str(), khashes.c_str(), rate.c_str());
}

static void netKpiTick(unsigned long mElapsed);

void esp32_2432S028R_MinerScreen(unsigned long mElapsed)
{
  if (g_onb)
  {
    (void)getMiningData(mElapsed); // keep the per-second hashrate sample ticking
    return;             // onboarding owns the panel
  }
  if (g_hudVisible)
  {
    (void)getMiningData(mElapsed); // keep the per-second hashrate sample ticking
    return;             // HUD drawer owns the panel
  }
  if (restorePage > 0 && restorePage < currentDisplayDriver->num_cyclic_screens)
  {
    // First tick after boot: go straight to the page that was showing before.
    // Must NOT hold g_displayMutex here: the target cyclic screen locks it
    // itself, and std::mutex is non-recursive, so double-locking on this same
    // thread deadlocks and freezes the panel on the INITIALIZING splash while
    // the mining core keeps running.
    int p = restorePage;
    restorePage = 0;
    currentDisplayDriver->current_cyclic_screen = p;
    currentDisplayDriver->cyclic_screens[p](mElapsed);
    return;
  }
  std::unique_lock<std::mutex> lock(g_displayMutex);
  restorePage = 0;
  mining_data data = getMiningData(mElapsed);
  extern volatile bool g_serialMuted;
  if (!shotOn && !g_serialMuted)
  {
    s_displayLock = &lock;
    netKpiTick(mElapsed); // price / fee / global hashrate for the web dashboard (runs on screen 0)
    refreshPool();
    if (!lock.owns_lock())
      lock.lock();
    s_displayLock = nullptr;
  }
  uiLive = true;
  ensureChrome(SCR_MINE);

  float kh = data.currentHashRate.toFloat();
  noteHashrate(kh);
  gaugeTarget = constrain(kh / G_MAX_KH, 0.0f, 1.0f);
  roundTarget = roundFill(kh); // inner ring = guesses this round vs a typical block of this coin
  uint32_t sh = data.completedShares.toInt();
  if (sh > lastShares && lastShares != 0)
    shareFlashUntil = millis() + 1500;
  lastShares = sh;

  MineV m;
  m.hdr = liveHeader(data.currentTime);
  fillMine(m, data.currentHashRate, sh, data.blockTimeSec, (double)data.blockHashes);
  rainTick(m); // Screen 1 piles: reads the sample ring / share log (<= 1/s)
  lastMine = m;
  lastMineMs = millis();
  haveMine = true;
  paintMine(m);

  logShare(data.completedShares, data.totalKHashes, data.currentHashRate);
}

void esp32_2432S028R_OddsScreen(unsigned long mElapsed)
{
  esp32_2432S028R_MinerScreen(mElapsed);
}

// An HTTPS fetch needs ~40 KB of heap for TLS. With Wi-Fi, the web server and
// the 26 KB widget sprite all resident, the handshake failed with
// "BIGNUM - Memory allocation failed". Lend the sprite's buffer to the fetch
// and take it back right after.
template <typename F>
static auto withTlsHeap(F fetch) -> decltype(fetch())
{
  const bool soon = marketFetchSoon();
  const bool lend = wgtReady && soon;
  if (lend)
  {
    wgt.deleteSprite();
    wgtReady = false;
  }
  if (soon)
  {
    g_tlsLoan = true;
    dropDisplayLockForFetch();
  }
  auto r = fetch();
  if (soon)
  {
    restoreDisplayLockAfterFetch();
    g_tlsLoan = false;
  }
  if (lend)
    ensureWgtReady();
  return r;
}

// Price, fee and global hashrate (mempool / price APIs) feed the web
// dashboard's network numbers. The WORLD page used to fetch them; now the ODDS
// page does, on the same throttles (price 1 min, global 2 min). Called with
// the display mutex held: the TLS fetch borrows the widget sprite's heap.
static void netKpiTick(unsigned long mElapsed)
{
  (void)withTlsHeap([&] { return getCoinData(mElapsed); });
}

#if CYD_WORLD_SCREEN
void esp32_2432S028R_WorldScreen(unsigned long mElapsed)
{
  if (g_onb)
  {
    (void)getCoinData(mElapsed);
    return;
  }
  std::lock_guard<std::mutex> lock(g_displayMutex);
  coin_data data = withTlsHeap([&] { return getCoinData(mElapsed); });
  refreshPool();
  uiLive = true;
  ensureChrome(SCR_WORLD);
  noteHashrate(data.currentHashRate.toFloat());

  WorldV w;
  w.hdr = liveHeader(data.currentTime);
  fillWorld(w, data.currentHashRate.toFloat(), data.btcPrice, data.halfHourFee.toInt());
  paintWorld(w);

  logShare(data.completedShares, data.totalKHashes, data.currentHashRate);
}
#endif

// --------------------------------------------------------- driver plumbing --

static void touchTask(void *);
void esp32_2432S028R_AlternateRotation(void);
static void persistRotation(int rot);

// ------------------------------------------------------------- onboarding --
// First boot (or after "Recalibrate touch" / "Recalibrate colors" on the web
// Display tab) the CYD walks through two short checks on its own screen:
//
//   1. Touch: tap 4 crosshairs, then tap a dot to verify (within 15 px, else
//      redo). The fit is stored as a TFT_eTouch Calibation {x0,x1,y0,y1,
//      rel_rotation} in raw XPT2046 units, so it stays valid when the screen
//      rotation changes; TFT_eTouch applies the rotation at read time.
//   2. Colors: a big Bitcoin-orange square, "Orange" / "Not orange". Not
//      orange flips the panel polarity and asks "orange now?".
//
// Both answers land in /config.json (touchCalibrated + touchCal,
// colorCalibrated + invertColors). It runs on the touch task after boot, so
// mining, Wi-Fi and the web UI keep running while it waits (and
// /api/screenshot shows the prompt). Holding BOOT for 1.5 s skips the
// current step with the defaults, so a dead touch panel can't lock the UI.
// Serial 'o'/'y' and 'x'/'n' answer the colour step, for headless testing.

#if defined(TFT_INVERSION_ON)
#define CYD_PANEL_INVERT_DEFAULT true
#else
#define CYD_PANEL_INVERT_DEFAULT false
#endif

#define PIN_BOOT_BTN 0
#define OB_INSET 20
#define OB_VERIFY_TOL 15

enum OnbState { OB_OFF = 0, OB_TOUCH, OB_VERIFY, OB_COLOR_ASK, OB_COLOR_CONFIRM };
static bool obHaveConfig = false;
static int obTarget = 0;
static int32_t obRawX[4], obRawY[4];
static int obLandX = -1, obLandY = -1, obErr = -1;
static int obColorRound = 0;
static const char *obNote = "";
static const TFT_eTouchBase::Calibation CAL_DEFAULT = {233, 3785, 3731, 120, 2};
static TFT_eTouchBase::Calibation obPrevCal = CAL_DEFAULT;

static void obTargetXY(int i, int &x, int &y)
{
  const int W = tft.width(), H = tft.height();
  x = (i == 1 || i == 2) ? W - 1 - OB_INSET : OB_INSET;
  y = (i >= 2) ? H - 1 - OB_INSET : OB_INSET;
}

static void obColorButtons(int &by, int &bw, int &bh)
{
  const int W = tft.width(), H = tft.height(), pad = 10;
  bh = 56;
  bw = (W - 3 * pad) / 2;
  by = H - bh - pad;
}

static void obButton(TFT_eSPI &d, int x, int y, int w, int h, const char *label)
{
  const uint16_t fill = RGB565(20, 20, 20);
  d.fillRoundRect(x, dY(y), w, h, 8, fill);
  d.drawRoundRect(x, dY(y), w, h, 8, TFT_WHITE);
  d.setTextColor(TFT_WHITE, fill);
  d.setTextDatum(MC_DATUM);
  d.setTextSize(d.textWidth(label, 2) * 2 + 12 < w ? 2 : 1);
  d.drawString(label, x + w / 2, dY(y + h / 2), 2);
  d.setTextSize(1);
}

// Paints the current onboarding step to out(): the panel, or a screenshot slice.
static void paintOnboarding()
{
  TFT_eSPI &d = out();
  const int W = tft.width(), H = tft.height();
  d.fillRect(0, dY(0), W, H, TFT_BLACK);
  d.setTextDatum(MC_DATUM);
  d.setTextSize(1);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  const int st = g_onb;
  if (st == OB_TOUCH || st == OB_VERIFY)
  {
    char hdr[40];
    if (st == OB_TOUCH)
      snprintf(hdr, sizeof(hdr), "Touch setup  %d / 4", obTarget + 1);
    else
      snprintf(hdr, sizeof(hdr), "Touch setup  check");
    d.drawString(hdr, W / 2, dY(H / 2 - 44), 2);
    d.drawString(st == OB_TOUCH ? "Tap the center of the cross" : "Tap the dot", W / 2, dY(H / 2 - 22), 2);
    d.setTextColor(RGB565(170, 170, 170), TFT_BLACK);
    if (obNote[0])
      d.drawString(obNote, W / 2, dY(H / 2 + 44), 2);
    d.drawString("Hold BOOT to skip", W / 2, dY(H / 2 + 66), 2);
    if (st == OB_TOUCH)
    {
      int x, y;
      obTargetXY(obTarget, x, y);
      d.drawFastHLine(x - 15, dY(y), 31, TFT_WHITE);
      d.drawFastVLine(x, dY(y - 15), 31, TFT_WHITE);
      d.drawCircle(x, dY(y), 7, TFT_WHITE);
    }
    else
    {
      const int x = W / 2, y = H / 2 + 12;
      d.fillCircle(x, dY(y), 6, TFT_WHITE);
      d.drawCircle(x, dY(y), 11, TFT_WHITE);
      if (obLandX >= 0)
      {
        d.drawFastHLine(obLandX - 6, dY(obLandY), 13, RGB565(247, 147, 26));
        d.drawFastVLine(obLandX, dY(obLandY - 6), 13, RGB565(247, 147, 26));
      }
    }
  }
  else
  {
    const int pad = 10, top = 34;
    int by, bw, bh;
    obColorButtons(by, bw, bh);
    d.drawString(st == OB_COLOR_ASK ? "What color is the big square?" : "Is the big square orange now?", W / 2, dY(top / 2), 2);
    d.fillRect(pad, dY(top), W - 2 * pad, by - pad - top, RGB565(247, 147, 26)); // Bitcoin orange #f7931a
    obButton(d, pad, by, bw, bh, st == OB_COLOR_ASK ? "Orange" : "Yes");
    obButton(d, 2 * pad + bw, by, bw, bh, st == OB_COLOR_ASK ? "Not orange" : "No");
  }
  d.setTextDatum(TL_DATUM);
}

static void obRepaint()
{
  std::lock_guard<std::mutex> lock(g_displayMutex);
  paintOnboarding();
}

static void obSave()
{
  // No config yet means the Wi-Fi setup portal still has to run; writing a
  // config now would skip it. The portal's own save persists these fields.
  if (obHaveConfig)
    nvMem.saveConfig(&Settings);
}

static TFT_eTouchBase::Calibation calFromSettings()
{
  TFT_eTouchBase::Calibation c = {Settings.touchCal[0], Settings.touchCal[1], Settings.touchCal[2],
                                  Settings.touchCal[3], (uint8_t)(Settings.touchCal[4] & 3)};
  return c;
}

static void obStartTouch()
{
  obTarget = 0;
  obLandX = obLandY = obErr = -1;
  g_onb = OB_TOUCH;
  obRepaint();
}

static void obStartColor()
{
  obColorRound = 0;
  g_onb = OB_COLOR_ASK;
  Serial.println("CYD colors: not calibrated, asking (serial: o=orange/yes, x=not orange/no)");
  obRepaint();
}

static void obFinish()
{
  g_onb = OB_OFF;
  std::lock_guard<std::mutex> lock(g_displayMutex);
  tft.fillScreen(C_BG);
  resetWidgets();
  memset(segLvl, 0xFF, sizeof(segLvl)), memset(rndLvl, 0xFF, sizeof(rndLvl)), memset(hexShown, 0, sizeof(hexShown)), jobRingInvalidate();
  if (uiLive)
  {
    uiScreen = -1; // next monitor tick repaints the whole page
  }
  else if (g_lastStatic == 2)
    paintSetup(out());
  else
    paintLoading(out());
  Serial.println("CYD onboarding: done");
}

static void obNext()
{
  if (!Settings.touchCalibrated)
    obStartTouch();
  else if (!Settings.colorCalibrated)
    obStartColor();
  else
    obFinish();
}

static uint16_t clampRaw(long v) { return (uint16_t)(v < 0 ? 0 : (v > 4095 ? 4095 : v)); }

// Linear fit of raw (r) against screen (s) at two screen positions a < b,
// extrapolated to pixels 0 and smax. Returns false when the span is too small.
static bool fitAxis(float rA, float rB, int a, int b, int smax, uint16_t &r0, uint16_t &r1)
{
  const float k = (rB - rA) / (float)(b - a);
  if (fabsf(k * smax) < 800.0f)
    return false;
  r0 = clampRaw(lroundf(rA - k * a));
  r1 = clampRaw(lroundf(rA + k * (smax - a)));
  return r0 != r1;
}

// Builds a rotation-independent Calibation from the 4 targets tapped in the
// current rotation. Detects axis swap from which raw axis moved left-right.
static bool obComputeCal(TFT_eTouchBase::Calibation &c)
{
  const int W = tft.width(), H = tft.height();
  const int rot = tft.getRotation() & 3;
  int xl, yt, xr, yb;
  obTargetXY(0, xl, yt);
  obTargetXY(2, xr, yb);
  // averages per side: targets 0=TL 1=TR 2=BR 3=BL
  const float rxL = (obRawX[0] + obRawX[3]) / 2.0f, rxR = (obRawX[1] + obRawX[2]) / 2.0f;
  const float ryL = (obRawY[0] + obRawY[3]) / 2.0f, ryR = (obRawY[1] + obRawY[2]) / 2.0f;
  const float rxT = (obRawX[0] + obRawX[1]) / 2.0f, rxB = (obRawX[3] + obRawX[2]) / 2.0f;
  const float ryT = (obRawY[0] + obRawY[1]) / 2.0f, ryB = (obRawY[3] + obRawY[2]) / 2.0f;
  const bool swap = fabsf(ryR - ryL) > fabsf(rxR - rxL);
  if (!swap)
  {
    // d_rot 0: sx = (rx - x0) * (W-1) / (x1 - x0), sy = (ry - y0) * (H-1) / (y1 - y0)
    if (!fitAxis(rxL, rxR, xl, xr, W - 1, c.x0, c.x1)) return false;
    if (!fitAxis(ryT, ryB, yt, yb, H - 1, c.y0, c.y1)) return false;
    c.rel_rotation = rot;
  }
  else
  {
    // d_rot 1: sx = (ry - y0) * (W-1) / (y1 - y0), sy = (H-1) - (rx - x0) * (H-1) / (x1 - x0)
    if (!fitAxis(ryL, ryR, xl, xr, W - 1, c.y0, c.y1)) return false;
    // u = (H-1) - sy grows from bottom to top
    if (!fitAxis(rxB, rxT, (H - 1) - yb, (H - 1) - yt, H - 1, c.x0, c.x1)) return false;
    c.rel_rotation = (rot + 3) & 3;
  }
  return true;
}

// Press tracking shared by the touch steps. Returns true once per completed
// tap (press of >= 5 samples, then release) with the averaged value.
struct TapAcc
{
  int n = 0;
  int32_t sx = 0, sy = 0;
};
static TapAcc obAcc;
static bool obTap(bool down, int32_t x, int32_t y, int32_t &ox, int32_t &oy)
{
  if (down)
  {
    if (++obAcc.n > 2) // drop the first samples while the pen settles
    {
      obAcc.sx += x;
      obAcc.sy += y;
    }
    return false;
  }
  const int n = obAcc.n - 2;
  const bool ok = n >= 3;
  if (ok)
  {
    ox = obAcc.sx / n;
    oy = obAcc.sy / n;
  }
  obAcc = TapAcc();
  return ok;
}

// BOOT hold: get out of onboarding entirely, keeping what's in use now.
static void obSkipAll()
{
  if (!Settings.touchCalibrated)
  {
    touch.setCalibration(obPrevCal);
    Settings.touchCal[0] = obPrevCal.x0;
    Settings.touchCal[1] = obPrevCal.x1;
    Settings.touchCal[2] = obPrevCal.y0;
    Settings.touchCal[3] = obPrevCal.y1;
    Settings.touchCal[4] = obPrevCal.rel_rotation;
    Settings.touchCalibrated = true;
  }
  if (!Settings.colorCalibrated)
  {
    Settings.invertColors = invertColors;
    Settings.colorCalibrated = true;
  }
  Serial.printf("CYD onboarding: skipped with BOOT, keeping touch {%u,%u,%u,%u,%u} invertColors=%d\n",
                obPrevCal.x0, obPrevCal.x1, obPrevCal.y0, obPrevCal.y1, obPrevCal.rel_rotation, (int)invertColors);
  obSave();
  obFinish();
}

// Diagnostics + web escape hatch (GET /api/onboarding, POST /api/onboarding/skip)
static volatile bool obSkipReq = false;
static uint32_t obPolls = 0, obRawHits = 0, obXyHits = 0, obLastHitMs = 0;
static TFT_eTouchBase::Measure obLastRaw = {};

String cydOnboardingJson()
{
  char b[300];
  snprintf(b, sizeof(b),
           "{\"step\":%d,\"target\":%d,\"touchCalibrated\":%s,\"colorCalibrated\":%s,\"invertColors\":%s,"
           "\"boot\":%d,\"polls\":%lu,\"rawHits\":%lu,\"xyHits\":%lu,\"lastHitAgoMs\":%ld,"
           "\"lastRaw\":[%u,%u,%u,%u,%u]}",
           (int)g_onb, obTarget, Settings.touchCalibrated ? "true" : "false", Settings.colorCalibrated ? "true" : "false",
           Settings.invertColors ? "true" : "false", digitalRead(PIN_BOOT_BTN), (unsigned long)obPolls,
           (unsigned long)obRawHits, (unsigned long)obXyHits, obLastHitMs ? (long)(millis() - obLastHitMs) : -1L,
           obLastRaw.x, obLastRaw.y, obLastRaw.z1, obLastRaw.z2, obLastRaw.rz);
  return String(b);
}

void cydOnboardingSkip()
{
  if (g_onb)
    obSkipReq = true;
}

static unsigned long obBootSince = 0;
static bool obBootLatched = false;

// One 20 ms tick of the onboarding state machine (touch task).
static void onboardingTick()
{
  // BOOT escape (active low). Must be released before it can skip again.
  if (digitalRead(PIN_BOOT_BTN) == LOW)
  {
    if (!obBootSince) obBootSince = millis();
    if (!obBootLatched && millis() - obBootSince > 1500)
    {
      obBootLatched = true;
      obSkipAll();
      return;
    }
  }
  else
  {
    obBootSince = 0;
    obBootLatched = false;
  }

  const int st = g_onb;
  {
    // diagnostics: raw controller readout every 200 ms, and a heartbeat
    static unsigned long lastDiag = 0, lastBeat = 0;
    TFT_eTouchBase::Measure m;
    const bool d = touch.getRaw(m);
    int16_t gx = -1, gy = -1;
    const bool gd = touch.getXY(gx, gy);
    obPolls++;
    if (d)
    {
      obRawHits++;
      obLastRaw = m;
      obLastHitMs = millis();
    }
    if (gd)
      obXyHits++;
    if ((d || gd) && millis() - lastDiag > 200)
    {
      lastDiag = millis();
      Serial.printf("CYD touch diag: st=%d raw=%d x=%u y=%u z1=%u z2=%u rz=%u xy=%d (%d,%d)\n",
                    st, (int)d, m.x, m.y, m.z1, m.z2, m.rz, (int)gd, gx, gy);
    }
    if (millis() - lastBeat > 3000)
    {
      lastBeat = millis();
      Serial.printf("CYD onboarding: st=%d target=%d boot=%d\n", st, obTarget, digitalRead(PIN_BOOT_BTN));
    }
  }
  if (Serial.peek() == 's' || obSkipReq)
  {
    if (!obSkipReq)
      Serial.read();
    obSkipReq = false;
    obSkipAll();
    return;
  }
  if (st == OB_TOUCH)
  {
    uint16_t x, y, z1, z2, rz;
    const bool down = touch.getRaw(x, y, z1, z2, rz);
    int32_t ax, ay;
    if (obTap(down, x, y, ax, ay))
    {
      obRawX[obTarget] = ax;
      obRawY[obTarget] = ay;
      Serial.printf("CYD touch: target %d raw %ld,%ld\n", obTarget, (long)ax, (long)ay);
      if (++obTarget < 4)
      {
        obNote = "";
        obRepaint();
        return;
      }
      TFT_eTouchBase::Calibation c;
      if (!obComputeCal(c))
      {
        obNote = "Taps didn't line up, again";
        obStartTouch();
        return;
      }
      Serial.printf("CYD touch: fit {%u,%u,%u,%u,%u}\n", c.x0, c.x1, c.y0, c.y1, c.rel_rotation);
      touch.setCalibration(c); // candidate; the verify step decides
      obNote = "";
      obLandX = obLandY = -1;
      g_onb = OB_VERIFY;
      obRepaint();
    }
  }
  else if (st == OB_VERIFY)
  {
    int16_t x = 0, y = 0;
    const bool down = touch.getXY(x, y);
    int32_t ax, ay;
    if (obTap(down, x, y, ax, ay))
    {
      const int tx = tft.width() / 2, ty = tft.height() / 2 + 12;
      obLandX = ax;
      obLandY = ay;
      obErr = (int)lroundf(sqrtf((float)((ax - tx) * (ax - tx) + (ay - ty) * (ay - ty))));
      Serial.printf("CYD touch: verify landed %ld,%ld, off by %d px\n", (long)ax, (long)ay, obErr);
      if (obErr <= OB_VERIFY_TOL)
      {
        TFT_eTouchBase::Calibation &c = touch.calibration();
        Settings.touchCal[0] = c.x0;
        Settings.touchCal[1] = c.x1;
        Settings.touchCal[2] = c.y0;
        Settings.touchCal[3] = c.y1;
        Settings.touchCal[4] = c.rel_rotation;
        Settings.touchCalibrated = true;
        obPrevCal = c;
        obSave();
        obNote = "";
        obRepaint(); // show where it landed for a moment
        vTaskDelay(600 / portTICK_PERIOD_MS);
        obNext();
      }
      else
      {
        static char note[40];
        snprintf(note, sizeof(note), "Off by %d px, let's redo", obErr);
        obNote = note;
        obRepaint();
        vTaskDelay(1200 / portTICK_PERIOD_MS);
        touch.setCalibration(obPrevCal);
        obStartTouch();
      }
    }
  }
  else if (st == OB_COLOR_ASK || st == OB_COLOR_CONFIRM)
  {
    int choice = -1;
    if (Serial.available())
    {
      int c = tolower(Serial.read());
      if (c == 'o' || c == 'y') choice = 0;
      if (c == 'x' || c == 'n') choice = 1;
    }
    int16_t x = 0, y = 0;
    const bool down = touch.getXY(x, y);
    int32_t ax, ay;
    if (choice < 0 && obTap(down, x, y, ax, ay))
    {
      int by, bw, bh;
      obColorButtons(by, bw, bh);
      if (ay >= by - 10) // anywhere in the bottom strip, split by halves
        choice = ax < tft.width() / 2 ? 0 : 1;
    }
    if (choice < 0)
      return;
    bool save = choice == 0; // "Orange" / "Yes": what's on screen is right
    if (!save && st == OB_COLOR_ASK)
    {
      applyPanelInvert(!invertColors); // wrong polarity: flip and confirm
      g_onb = OB_COLOR_CONFIRM;
      obRepaint();
      return;
    }
    if (!save)
    {
      applyPanelInvert(!invertColors); // neither looked right: back to the first question
      if (++obColorRound >= 3)
        save = true; // don't loop forever; the Display tab can redo it
      else
      {
        g_onb = OB_COLOR_ASK;
        obRepaint();
        return;
      }
    }
    Settings.invertColors = invertColors;
    Settings.colorCalibrated = true;
    obSave();
    Serial.printf("CYD colors: calibrated, invertColors=%d (%s)\n", (int)Settings.invertColors,
                  obHaveConfig ? "saved to /config.json" : "saved with first setup");
    obNext();
  }
}

static volatile bool g_backlightReady = false;
static volatile int g_currentDuty = 255;

void esp32_2432S028R_Init(void)
{
  tft.init();
  // No tft.initDMA(): see wEnd(). With DMA disabled every dmaWait() is a no-op.
  const bool haveConfig = nvMem.loadConfig(&Settings);
  if (!haveConfig)
    Settings.invertColors = CYD_PANEL_INVERT_DEFAULT; // fresh flash: best guess, calibration confirms
  else if (Settings.invertLegacy)
  {
    // Config written by older firmware stored the setting XOR'd with
    // TFT_INVERSION_ON. Convert once so the panel looks exactly as before;
    // the calibration prompt below then confirms (or flips) it.
    Settings.invertColors = Settings.invertColors != CYD_PANEL_INVERT_DEFAULT;
    Settings.invertLegacy = false;
  }
  applyPanelInvert(Settings.invertColors);
  Settings.screenRotation = 0;
  Settings.flipDisplay = false;
  persistRotation(0);
  tft.setRotation(0); // 0=Portrait only (USB / charger at bottom)
  tft.setSwapBytes(true);
  if (invertColors)
  {
    tft.writecommand(ILI9341_GAMMASET);
    tft.writedata(2);
    delay(120);
    tft.writecommand(ILI9341_GAMMASET); // Gamma curve selected
    tft.writedata(1);
  }
#ifndef CYD_TOUCH_SHARED_SPI
  hSPI.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, ETOUCH_CS);
#endif
  touch.init(); // CS pin only; never re-begins the bus

  // Backlight: LEDC channel 0, 5kHz, 8 bit (0-255 duty)
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BL, 0);
  int initBright = Settings.Brightness > 0 ? Settings.Brightness : 255;
  g_currentDuty = initBright;
  ledcWrite(0, initBright);
  g_backlightReady = true;

  // Touch mapping: the on-device calibration when there is one, else the
  // stock CYD constants (still the start point for calibrating).
  obPrevCal = Settings.touchCalibrated ? calFromSettings() : CAL_DEFAULT;
  if (abs((int)obPrevCal.x1 - (int)obPrevCal.x0) < 500 || abs((int)obPrevCal.y1 - (int)obPrevCal.y0) < 500)
  {
    // garbage/zeroed calibration would divide by zero in TFT_eTouch::transform()
    Serial.println("CYD touch: stored calibration invalid, using defaults and asking again");
    obPrevCal = CAL_DEFAULT;
    Settings.touchCalibrated = false;
  }
  touch.setCalibration(obPrevCal);
  Serial.printf("CYD touch: %s {%u,%u,%u,%u,%u}\n", Settings.touchCalibrated ? "calibrated" : "default",
                obPrevCal.x0, obPrevCal.x1, obPrevCal.y0, obPrevCal.y1, obPrevCal.rel_rotation);
  pinMode(PIN_BOOT_BTN, INPUT_PULLUP);
  obHaveConfig = haveConfig;
  xTaskCreatePinnedToCore(touchTask, "cydTouch", 4096, NULL, 1, NULL, 0);

  loadUiPrefs();
  rainLoad(); // Screen 1 piles survive a reboot
  esp32_2432S028R_SetTheme(Settings.displayTheme);

  if (render.loadFont(NotoSans_Bold, sizeof(NotoSans_Bold)))
  {
    Serial.println("Initialise error");
    return;
  }

#ifdef HAS_RGB_LED
  rgbLedInit();
  buzzerInit();
#else
  pinMode(LED_PIN, OUTPUT);
  pinMode(LED_PIN_B, OUTPUT);
  pinMode(LED_PIN_G, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  digitalWrite(LED_PIN_B, HIGH);
  digitalWrite(LED_PIN_G, HIGH);
#endif
  pData.bestDifficulty = "0";
  pData.workersHash = "0";
  pData.workersCount = 0;

  resetWidgets();
  memset(segLvl, 0xFF, sizeof(segLvl)), memset(rndLvl, 0xFF, sizeof(rndLvl)), memset(hexShown, 0, sizeof(hexShown)), jobRingInvalidate();


  // Touch first (the colour step needs taps to land), then colours.
  if (!Settings.touchCalibrated || !Settings.colorCalibrated)
    obNext();
}

void esp32_2432S028R_AlternateScreenState(void)
{
  Serial.println("Switching display state");
  if (!g_backlightReady)
    return;
  // Switching the duty cycle for the ledc channel, where the TFT_BL pin is attached.
  if (g_currentDuty > 0)
  {
    g_currentDuty = 0;
    ledcWrite(0, 0);
  }
  else
  {
#ifdef HAS_BACKLIGHT_CONTROL
    g_currentDuty = backlightLevel();
#else
    g_currentDuty = Settings.Brightness > 0 ? Settings.Brightness : 255;
#endif
    ledcWrite(0, g_currentDuty);
  }
#ifdef HAS_RGB_LED
  rgbLedTick();
#endif
}

// Save the orientation into the main config file, same field the portal and
// LAN page use. Load a fresh copy first so only this one value changes
// (the in-memory Settings can hold portal defaults that must not be saved).
static void persistRotation(int rot)
{
  Settings.screenRotation = rot;
  Settings.flipDisplay = (rot == 3);
  TSettings stored;
  if (nvMem.loadConfig(&stored))
  {
    stored.screenRotation = rot;
    stored.flipDisplay = (rot == 3);
    nvMem.saveConfig(&stored);
  }
}

void esp32_2432S028R_AlternateRotation(void)
{
  // Device is fixed to portrait only with charger at bottom (rotation 0)
  tft.setRotation(0);
}

void esp32_2432S028R_LoadingScreen(void)
{
  uiLive = false;
  uiScreen = -1;
  g_lastStatic = 1;
  if (!g_onb)
    paintLoading(out());
}

void esp32_2432S028R_SetupScreen(void)
{
  uiLive = false;
  uiScreen = -1;
  g_lastStatic = 2;
  if (!g_onb)
    paintSetup(out());
}

void esp32_2432S028R_AnimateCurrentScreen(unsigned long frame)
{
  if (g_onb)
    return;
  panelSample(); // any screen: the MINE panel keeps its speed history and records
  if (!uiLive || uiScreen < 0)
    return;
  if (!g_displayMutex.try_lock())
    return;
  drawPulse(frame);
  if (uiScreen == SCR_MINE && fabsf(gaugeTarget - gaugeShown) > 0.002f)
  {
    gaugeShown += (gaugeTarget - gaugeShown) * 0.3f; // ease toward the measured rate
    gaugeDraw(tft, gaugeShown);
  }
  {
    static uint32_t seenBlk = 0;
    if (g_newBlockMs != seenBlk) { seenBlk = g_newBlockMs; rndDrain = roundShown > 0.05f; }
  }
  const float rt = rndDrain ? 0.0f : roundTarget; // a new block: empty first, then refill
  if (uiScreen == SCR_MINE && fabsf(rt - roundShown) > 0.002f)
  { // ~100 ms frames: a drain from full to empty takes about 1 s
    roundShown += (rt - roundShown) * 0.3f;
    if (fabsf(rt - roundShown) <= 0.02f) roundShown = rt;
    if (rndDrain && roundShown <= 0.05f) rndDrain = false;
    roundRingDraw(tft, roundShown, winnerZeros());
  }
  g_displayMutex.unlock();
}

unsigned long previousMillis = 0;

// Touch is sampled by its own small task at ~50Hz (the monitor loop is too
// slow and can block on network calls, which made taps get missed). It only
// records the gesture; all drawing stays on the monitor task.
enum TouchAction
{
  TA_NONE = 0,
  TA_NEXT,
  TA_PREV,
  TA_BACKLIGHT,
  TA_ACCENT,
  TA_CHARTMODE, // Mine: tap the MISS | SHARE | BLOCK band -> spectrogram -> rain -> target ruler
  TA_HUD_OPEN,
  TA_HUD_CLOSE,
  TA_HUD_THEME,
  TA_HUD_BRIGHT,
  TA_HUD_LED,
  TA_HUD_SOUND,
  TA_HUD_POOL,
  TA_HUD_CALIB
};
static volatile int pendingTouch = TA_NONE;
static uint32_t g_hudOpenMs = 0;
static volatile int g_hudArg = 0;

// Ambient light sensor (LDR on GPIO 34, ADC1) auto-dimming
#define PIN_LDR 34
#ifdef CYD_TOUCH_SHARED_SPI
// ------------------------------------------------- shared-bus touch health --
// The 2.4" board's XPT2046 hangs off TFT_eSPI's SPI peripheral, so anything
// else that begin()s that peripheral steals its MISO input: SDCard used the
// global SPI object (same VSPI unit, MISO 19) and every touch read then came
// back as zeros. SD now has its own unit (SD_ID=HSPI); the touch task also
// re-routes MISO back to GPIO12 once setup() is done, as a guard.
// GET /api/touchdiag reports what the controller actually returns.
struct TouchDiag
{
  uint16_t xpt[4] = {};   // last z1, z2, x, y (12 bit)
  uint16_t temp = 0;      // TEMP0: answers whether or not the panel is pressed
  uint32_t reads = 0, nonZero = 0, irq36Low = 0, samples = 0;
};
static TouchDiag tdiag;

static uint16_t xptCmd(SPIClass &spi, uint8_t cmd)
{
  spi.transfer(cmd);
  return (spi.transfer16(0x00) >> 3) & 0x0fff;
}

static void touchDiagRead()
{
  static const uint8_t cmds[4] = {0xB1, 0xC1, 0xD1, 0x91}; // z1 z2 x y
  SPIClass &spi = TFT_eSPI::getSPIinstance();
  uint16_t v[4];
  spi.beginTransaction(SPISettings(SPI_TOUCH_FREQUENCY, MSBFIRST, SPI_MODE0));
  digitalWrite(TFT_CS, HIGH);
  digitalWrite(ETOUCH_CS, LOW);
  for (int i = 0; i < 4; i++)
    v[i] = xptCmd(spi, cmds[i]);
  xptCmd(spi, 0x87); // TEMP0, reference on (first conversion settles it)
  tdiag.temp = xptCmd(spi, 0x87);
  xptCmd(spi, 0x90); // back to power-down with PENIRQ enabled
  digitalWrite(ETOUCH_CS, HIGH);
  spi.endTransaction();
  memcpy(tdiag.xpt, v, sizeof(v));
  tdiag.reads++;
  if (v[0] | v[1] | v[2] | v[3])
    tdiag.nonZero++;
}

static void touchDiagTick()
{
  static unsigned long last = 0;
  static bool rerouted = false;
  tdiag.samples++;
  if (digitalRead(TOUCH_IRQ) == LOW)
    tdiag.irq36Low++;
  if (!rerouted && millis() > 8000)
  {
    // setup() has finished with the SD card by now
    rerouted = true;
    std::lock_guard<std::mutex> lock(g_displayMutex);
    spiAttachMISO(TFT_eSPI::getSPIinstance().bus(), TFT_MISO);
  }
  if (millis() - last > 2000)
  {
    last = millis();
    touchDiagRead();
  }
}

String cydTouchDiagJson()
{
  char b[360];
  snprintf(b, sizeof(b),
           "{\"bus\":\"shared 14/13/12 cs%d\",\"temp\":%u,\"xpt\":[%u,%u,%u,%u],\"reads\":%lu,\"nonZero\":%lu,"
           "\"irqLowSamples\":%lu,\"samples\":%lu,\"irq\":%d,"
           "\"lastTap\":{\"x\":%d,\"y\":%d,\"action\":%d,\"agoMs\":%ld,\"count\":%lu},\"chartMode\":%d}",
           ETOUCH_CS, tdiag.temp, tdiag.xpt[0], tdiag.xpt[1], tdiag.xpt[2], tdiag.xpt[3],
           (unsigned long)tdiag.reads, (unsigned long)tdiag.nonZero, (unsigned long)tdiag.irq36Low,
           (unsigned long)tdiag.samples, digitalRead(TOUCH_IRQ),
           (int)g_lastTap.x, (int)g_lastTap.y, (int)g_lastTap.action,
           g_lastTap.count ? (long)(millis() - g_lastTap.ms) : -1L, (unsigned long)g_lastTap.count,
           (int)g_mineChartMode);
  return String(b);
}

void cydOpenHud()
{
  pendingTouch = TA_HUD_OPEN;
}

#endif

#define LDR_MIN_DUTY 15      // backlight floor in a dark room
#define LDR_RAW_DARK 3800    // ADC reading treated as "dark"
#define LDR_RAW_BRIGHT 500   // ADC reading treated as "bright"
static float ldrEma = -1.0f;
static unsigned long lastLdrCheck = 0;

static void touchTask(void *)
{
  bool wasDown = false;
  int downCount = 0;
  pinMode(PIN_LDR, INPUT); // CYD LDR photoresistor
#ifdef CYD_TOUCH_SHARED_SPI
  pinMode(TOUCH_IRQ, INPUT);
#endif
  for (;;)
  {
#ifdef CYD_TOUCH_SHARED_SPI
    touchDiagTick();
#endif
    if (g_onb != OB_OFF)
    {
      onboardingTick();
      vTaskDelay(20 / portTICK_PERIOD_MS);
      continue;
    }
    int16_t t_x, t_y;
    bool down = touch.getXY(t_x, t_y);
    if (down)
    {
      if (++downCount == 2 && !wasDown) // two consecutive samples: real press, act once per touch
      {
        wasDown = true;
        if (ledcRead(0) == 0)
        {
          pendingTouch = TA_BACKLIGHT; // dark screen: any touch wakes it
        }
        else if (g_hudVisible)
        {
          const int hx = 8, hy = 20, hw = 224, hh = 264;
          if (t_x < hx || t_x > hx + hw || t_y < hy || t_y > hy + hh)
          {
            pendingTouch = TA_HUD_CLOSE;
          }
          else if (t_x >= hx + hw - 30 && t_y <= hy + 22)
          {
            pendingTouch = TA_HUD_CLOSE;
          }
          else if (t_y >= hy + 35 && t_y <= hy + 57)
          {
            for (int i = 0; i < THEME_COUNT; i++)
            {
              int swX = hx + 6 + i * 35;
              if (t_x >= swX - 2 && t_x <= swX + 34)
              {
                pendingTouch = TA_HUD_THEME;
                g_hudArg = i;
                break;
              }
            }
          }
          else if (t_y >= hy + 67 && t_y <= hy + 91)
          {
            for (int j = 0; j < 5; j++)
            {
              int bX = hx + 6 + j * 42;
              if (t_x >= bX - 2 && t_x <= bX + 41)
              {
                pendingTouch = TA_HUD_BRIGHT;
                g_hudArg = j;
                break;
              }
            }
          }
          else if (t_y >= hy + 101 && t_y <= hy + 125)
          {
            const int lValues[4] = {LED_MODE_OFF, LED_MODE_STATUS, LED_MODE_REACTIVE, LED_MODE_SHARE_PULSE};
            for (int k = 0; k < 4; k++)
            {
              int lX = hx + 6 + k * 53;
              if (t_x >= lX - 2 && t_x <= lX + 51)
              {
                pendingTouch = TA_HUD_LED;
                g_hudArg = lValues[k];
                break;
              }
            }
          }
          else if (t_y >= hy + 135 && t_y <= hy + 159 && t_x >= hx + 6 && t_x <= hx + hw - 6)
          {
            pendingTouch = TA_HUD_SOUND;
          }
          else if (t_y >= hy + 169 && t_y <= hy + 193 && t_x >= hx + 6 && t_x <= hx + hw - 6)
          {
            pendingTouch = TA_HUD_POOL;
          }
          else if (t_y >= hy + 195 && t_y <= hy + 219 && t_x >= hx + 6 && t_x <= hx + hw - 6)
          {
            pendingTouch = TA_HUD_CALIB;
          }
        }
        else
        {
          if (t_y < HDR_H + 4 && t_x > (isPortrait() ? 175 : 235))
            pendingTouch = TA_BACKLIGHT; // top-right: backlight on/off
          else if (isPortrait() && t_y < HDR_H + 10 && t_x < 85)
            pendingTouch = TA_HUD_OPEN; // top-left (Coin/Pool badge): open Quick HUD!
          // Mine (portrait): the band is the documented target, but with only
          // one cyclic screen a tap anywhere else used to fall through to
          // NEXT/PREV and do nothing. Any tap on the chart, or anywhere at all
          // when there is no other page to cycle to, cycles Screen 0 -> 1 -> 2.
          else if (uiScreen == SCR_MINE && isPortrait() &&
                   (mineChartBandHit(t_x, t_y) || mineChartBodyHit(t_x, t_y) ||
                    currentDisplayDriver->num_cyclic_screens <= 1))
            pendingTouch = TA_CHARTMODE;
          else
            pendingTouch = t_x > (isPortrait() ? 120 : 160) ? TA_NEXT : TA_PREV;
        }
        g_lastTap.x = t_x;
        g_lastTap.y = t_y;
        g_lastTap.action = (int8_t)pendingTouch;
        g_lastTap.ms = millis();
        g_lastTap.count++;
      }
      else if (downCount == 45 && !g_hudVisible && ledcRead(0) > 0) // ~900ms steady hold opens HUD
      {
        pendingTouch = TA_HUD_OPEN;
        g_lastTap.action = (int8_t)pendingTouch;
        g_lastTap.ms = millis();
        g_lastTap.count++;
      }
    }
    else
    {
      downCount = 0;
      wasDown = false;
    }

    // Auto-dimming: continuous perceptual curve on LDR (GPIO 34, ADC1)
    unsigned long now = millis();
    if (g_backlightReady && (now - lastLdrCheck >= 100))
    {
      lastLdrCheck = now;
      if (g_currentDuty > 0 && Settings.Brightness == 0) // only adapt if backlight is active and in AUTO mode
      {
        int raw = analogRead(PIN_LDR);
        // EMA smoothing (alpha 0.05) so passing shadows don't pump the light.
        ldrEma = (ldrEma < 0) ? (float)raw : (0.05f * (float)raw + 0.95f * ldrEma);
        // CYD LDR divider reads high in the dark (~3500-4095) and low in
        // bright light (~200-1000). Continuous non-linear curve: dark -> 15 (5.9%), bright -> 255 (100%).
        float rawClamped = constrain(ldrEma, (float)LDR_RAW_BRIGHT, (float)LDR_RAW_DARK);
        // normalized light level: 0.0 = total dark, 1.0 = full bright
        float lightNorm = (float)(LDR_RAW_DARK - rawClamped) / (float)(LDR_RAW_DARK - LDR_RAW_BRIGHT);
        // Quadratic exponential response curve for human eye perceptual linearity:
        float curve = lightNorm * lightNorm;
        int targetDuty = LDR_MIN_DUTY + (int)(curve * (255 - LDR_MIN_DUTY) + 0.5f);
        targetDuty = constrain(targetDuty, LDR_MIN_DUTY, 255);

        if (abs(g_currentDuty - targetDuty) > 2)
        {
          // slew a few steps per tick for a silky smooth fade
          int stepSz = abs(targetDuty - g_currentDuty) > 24 ? 5 : 2;
          int newDuty = g_currentDuty + (targetDuty > g_currentDuty ? stepSz : -stepSz);
          g_currentDuty = constrain(newDuty, LDR_MIN_DUTY, 255);
          ledcWrite(0, g_currentDuty);
        }
      }
    }

    buzzerTick();

    vTaskDelay(20 / portTICK_PERIOD_MS);
  }
}

static void drawHudOverlay()
{
  const int hx = 8, hy = 20, hw = 224, hh = 264;
  TFT_eSPI &d = out();
  d.fillRoundRect(hx, dY(hy), hw, hh, 6, C_PANEL);
  d.drawRoundRect(hx, dY(hy), hw, hh, 6, C_EDGE);
  d.drawFastHLine(hx + 6, dY(hy + 22), hw - 12, C_EDGE);

  // Title & [X] close button
  text(d, "QUICK CONTROLS", hx + 10, dY(hy + 6), 12, C_GOLD, C_PANEL, Align::TopLeft);
  d.fillRoundRect(hx + hw - 24, dY(hy + 4), 18, 15, 3, C_BG);
  d.drawRoundRect(hx + hw - 24, dY(hy + 4), 18, 15, 3, C_EDGE);
  text(d, "X", hx + hw - 15, dY(hy + 5), 10, C_TEXT, C_BG, Align::TopCenter);

  // Section 1: Themes
  text(d, "PALETTE:", hx + 10, dY(hy + 26), 10, C_DIM, C_PANEL, Align::TopLeft);
  text(d, THEMES[currentThemeIdx].name, hx + 58, dY(hy + 26), 10, C_TEXT, C_PANEL, Align::TopLeft);
  for (int i = 0; i < THEME_COUNT; i++)
  {
    int swX = hx + 6 + i * 35;
    int swY = hy + 38;
    d.fillRoundRect(swX, dY(swY), 32, 16, 3, THEMES[i].panel);
    d.fillRect(swX + 4, dY(swY + 3), 24, 10, THEMES[i].meter);
    if (i == currentThemeIdx)
      d.drawRoundRect(swX - 1, dY(swY - 1), 34, 18, 3, C_GOLD);
    else
      d.drawRoundRect(swX, dY(swY), 32, 16, 3, C_EDGE);
  }

  // Section 2: Backlight
  text(d, "BACKLIGHT:", hx + 10, dY(hy + 58), 10, C_DIM, C_PANEL, Align::TopLeft);
  const char *bLabels[5] = {"25%", "50%", "75%", "100%", "AUTO"};
  const uint8_t bValues[5] = {64, 128, 192, 255, 0};
  int curBIdx = (Settings.Brightness == 0) ? 4 : 0;
  if (Settings.Brightness > 0)
  {
    for (int j = 0; j < 4; j++)
    {
      if (abs((int)Settings.Brightness - (int)bValues[j]) < 32)
        curBIdx = j;
    }
  }
  for (int j = 0; j < 5; j++)
  {
    int bX = hx + 6 + j * 42;
    int bY = hy + 70;
    bool sel = (j == curBIdx);
    d.fillRoundRect(bX, dY(bY), 39, 18, 3, sel ? C_METER : C_BG);
    d.drawRoundRect(bX, dY(bY), 39, 18, 3, sel ? C_GOLD : C_EDGE);
    text(d, bLabels[j], bX + 20, dY(bY + 3), 10, sel ? C_BG : C_TEXT, sel ? C_METER : C_BG, Align::TopCenter);
  }

  // Section 3: RGB LED Reactive Stratum Glow
  text(d, "RGB LED:", hx + 10, dY(hy + 92), 10, C_DIM, C_PANEL, Align::TopLeft);
  const char *lLabels[4] = {"OFF", "AMBIENT", "REACTIVE", "PULSE"};
  const int lValues[4] = {LED_MODE_OFF, LED_MODE_STATUS, LED_MODE_REACTIVE, LED_MODE_SHARE_PULSE};
  int curLIdx = 2; // default reactive
  for (int k = 0; k < 4; k++)
  {
    if (Settings.ledMode == lValues[k]) curLIdx = k;
  }
  for (int k = 0; k < 4; k++)
  {
    int lX = hx + 6 + k * 53;
    int lY = hy + 104;
    bool sel = (k == curLIdx);
    d.fillRoundRect(lX, dY(lY), 49, 18, 3, sel ? C_METER : C_BG);
    d.drawRoundRect(lX, dY(lY), 49, 18, 3, sel ? C_GOLD : C_EDGE);
    text(d, lLabels[k], lX + 25, dY(lY + 3), 9, sel ? C_BG : C_TEXT, sel ? C_METER : C_BG, Align::TopCenter);
  }

  // Section 4: 8-Bit Alert Sound
  text(d, "ALERT SOUND (GPIO 26):", hx + 10, dY(hy + 126), 10, C_DIM, C_PANEL, Align::TopLeft);
  int sY = hy + 138;
  bool snd = Settings.buzzerEnabled;
  d.fillRoundRect(hx + 6, dY(sY), hw - 12, 18, 3, snd ? C_METER : C_BG);
  d.drawRoundRect(hx + 6, dY(sY), hw - 12, 18, 3, snd ? C_GOLD : C_EDGE);
  text(d, snd ? "SOUND: ON (MARIO COIN / FANFARE)" : "SOUND: MUTED", hx + hw / 2, dY(sY + 3), 10, snd ? C_BG : C_DIM, snd ? C_METER : C_BG, Align::TopCenter);

  // Section 5: Stratum Pool
  text(d, "STRATUM POOL:", hx + 10, dY(hy + 160), 10, C_DIM, C_PANEL, Align::TopLeft);
  String poolShort = activePoolAddress();
  if (poolShort.length() > 18)
    poolShort = poolShort.substring(0, 16) + "..";
  if (g_usingFallback)
    poolShort += " [FB]";
  text(d, poolShort.c_str(), hx + 94, dY(hy + 160), 10, g_usingFallback ? C_WARN : C_METER, C_PANEL, Align::TopLeft);
  int rY = hy + 173;
  d.fillRoundRect(hx + 6, dY(rY), hw - 12, 18, 3, C_BG);
  d.drawRoundRect(hx + 6, dY(rY), hw - 12, 18, 3, C_EDGE);
  text(d, g_usingFallback ? "TRY PRIMARY POOL" : "RECONNECT STRATUM", hx + hw / 2, dY(rY + 3), 10, g_usingFallback ? C_GOLD : C_TEXT, C_BG, Align::TopCenter);

  // Section 6: Touch Recalibration
  int cY = hy + 196;
  d.fillRoundRect(hx + 6, dY(cY), hw - 12, 18, 3, C_BG);
  d.drawRoundRect(hx + 6, dY(cY), hw - 12, 18, 3, C_EDGE);
  text(d, "START TOUCH RECALIBRATION", hx + hw / 2, dY(cY + 3), 10, C_WARN, C_BG, Align::TopCenter);

  // Dismiss Hint
  text(d, "Tap [X] or outside to close", hx + hw / 2, dY(hy + 224), 10, C_DIM, C_PANEL, Align::TopCenter);
}

void esp32_2432S028R_DoLedStuff(unsigned long frame)
{
  unsigned long currentMillis = millis();
  int action = pendingTouch;
  pendingTouch = TA_NONE;
  if (action != TA_NONE)
  {
    noteScreenActivity();
  }
  DisplayDriver *drv = currentDisplayDriver;
  switch (action)
  {
  case TA_BACKLIGHT:
    esp32_2432S028R_AlternateScreenState();
    break;
  case TA_ACCENT:
    break;
  case TA_CHARTMODE:
    g_mineChartReq = (int8_t)((g_mineChartMode + 1) % MINE_CHART_N);
    break;
  case TA_NEXT:
  case TA_PREV:
    if (drv->num_cyclic_screens > 1)
      drv->current_cyclic_screen = (drv->current_cyclic_screen + 1) % drv->num_cyclic_screens;
    break;
  case TA_HUD_OPEN:
    {
      std::lock_guard<std::mutex> lock(g_displayMutex);
      g_hudVisible = true;
      g_hudOpenMs = millis();
      drawHudOverlay();
    }
    break;
  case TA_HUD_CLOSE:
    {
      std::lock_guard<std::mutex> lock(g_displayMutex);
      g_hudVisible = false;
      uiScreen = -1;
      resetWidgets();
      clearScreen(out());
      ensureChrome(currentDisplayDriver->current_cyclic_screen);
      repaintCached(currentDisplayDriver->current_cyclic_screen);
    }
    break;
  case TA_HUD_THEME:
    {
      int theme = g_hudArg;
      g_hudOpenMs = millis();
      esp32_2432S028R_SetTheme(theme);
      std::lock_guard<std::mutex> lock(g_displayMutex);
      drawHudOverlay();
    }
    break;
  case TA_HUD_BRIGHT:
    {
      std::lock_guard<std::mutex> lock(g_displayMutex);
      g_hudOpenMs = millis();
      const uint8_t bValues[5] = {64, 128, 192, 255, 0};
      if (g_hudArg >= 0 && g_hudArg < 5)
      {
        uint8_t duty = bValues[g_hudArg];
        Settings.Brightness = duty;
        if (duty > 0)
        {
          g_currentDuty = duty;
          ledcWrite(0, duty);
        }
        else
        {
          // AUTO mode: calculate duty immediately from LDR
          int raw = analogRead(PIN_LDR);
          float rawClamped = constrain((float)raw, (float)LDR_RAW_BRIGHT, (float)LDR_RAW_DARK);
          float lightNorm = (float)(LDR_RAW_DARK - rawClamped) / (float)(LDR_RAW_DARK - LDR_RAW_BRIGHT);
          int targetDuty = LDR_MIN_DUTY + (int)(lightNorm * lightNorm * (255 - LDR_MIN_DUTY));
          g_currentDuty = constrain(targetDuty, LDR_MIN_DUTY, 255);
          ledcWrite(0, g_currentDuty);
        }
        drawHudOverlay();
      }
    }
    break;
  case TA_HUD_LED:
    {
      std::lock_guard<std::mutex> lock(g_displayMutex);
      g_hudOpenMs = millis();
      Settings.ledMode = g_hudArg;
      drawHudOverlay();
    }
    break;
  case TA_HUD_SOUND:
    {
      std::lock_guard<std::mutex> lock(g_displayMutex);
      g_hudOpenMs = millis();
      Settings.buzzerEnabled = !Settings.buzzerEnabled;
      if (Settings.buzzerEnabled)
        buzzerPlayClick();
      drawHudOverlay();
    }
    break;
  case TA_HUD_POOL:
    {
      std::lock_guard<std::mutex> lock(g_displayMutex);
      g_hudOpenMs = millis();
      requestPoolReconnect();
      int rY = 20 + 173;
      tft.fillRoundRect(8 + 6, rY, 224 - 12, 18, 3, C_BG);
      tft.drawRoundRect(8 + 6, rY, 224 - 12, 18, 3, C_GOLD);
      text(out(), "RECONNECTING...", 8 + 112, rY + 3, 10, C_GOLD, C_BG, Align::TopCenter);
    }
    break;
  case TA_HUD_CALIB:
    {
      Settings.touchCalibrated = false;
      nvMem.saveConfig(&Settings);
      delay(200);
      ESP.restart();
    }
    break;
  }

  if (g_hudVisible && (uint32_t)(millis() - g_hudOpenMs) > 15000)
  {
    std::lock_guard<std::mutex> lock(g_displayMutex);
    g_hudVisible = false;
    uiScreen = -1;
    resetWidgets();
    clearScreen(out());
    ensureChrome(currentDisplayDriver->current_cyclic_screen);
    repaintCached(currentDisplayDriver->current_cyclic_screen);
  }

  // Mine chart 0 -> 1 -> 0 (band tap or /api/minechart): applied here, on the
  // display task, under the display mutex; the frame key includes the mode,
  // so the next paint redraws the chart once and then goes back to deltas.
  if (g_mineChartReq >= 0)
  {
    std::lock_guard<std::mutex> lock(g_displayMutex);
    g_mineChartMode = (uint8_t)g_mineChartReq;
    g_mineChartReq = -1;
    if (!g_onb && uiLive && uiScreen == SCR_MINE)
      repaintCached(SCR_MINE);
  }

  // Screen changed by touch or the boot button: draw the new page right away
  // from the last values it showed; the next data tick refreshes them.
  // Under the display mutex: a web screenshot flips shotOn while it renders,
  // and an unlocked repaint here would land in the screenshot sprite instead
  // of the panel (the tap "did nothing" until the next data tick).
  if (!g_onb && uiLive && currentDisplayDriver->current_cyclic_screen != uiScreen)
  {
    std::lock_guard<std::mutex> lock(g_displayMutex);
    int s = currentDisplayDriver->current_cyclic_screen;
    ensureChrome(s);
    repaintCached(s);
  }
  if (uiLive)
    saveUiPrefs();

#ifdef HAS_RGB_LED
  rgbLedTick();
  buzzerTick();
#else
  switch (mMonitor.NerdStatus)
  {
  case NM_waitingConfig:
    digitalWrite(LED_PIN, LOW); // steady
    break;

  case NM_Connecting:
    if (currentMillis - previousMillis >= 500)
    {
      previousMillis = currentMillis;
      digitalWrite(LED_PIN, HIGH);
      digitalWrite(LED_PIN_B, !digitalRead(LED_PIN));
    }
    break;

  case NM_hashing:
    if (currentMillis - previousMillis >= 500)
    {
      previousMillis = currentMillis;
      digitalWrite(LED_PIN_B, HIGH);
      digitalWrite(LED_PIN, !digitalRead(LED_PIN));
    }
    break;
  }
#endif
}

// ---------------------------------------------------- runtime: screen capture --

bool esp32_2432S028R_CaptureBmp(Print &client, int screenIdx)
{
  int rot = g_shotRot >= 0 ? g_shotRot : tft.getRotation();
  bool portrait = (rot == 0 || rot == 2);
  int w = portrait ? 240 : 320;
  int h = portrait ? 320 : 240;
  // If the heap is fragmented (largest free block too small, seen after a
  // pool switch) retry with 16 slices.
  // 8 slices (9.6 KB) by default: with 4 (19.2 KB) the capture took most of
  // the largest free block, WiFi / lwIP ran out of buffers mid-transfer
  // (truncated shots, "SSL - Memory allocation failed", a WiFi drop).
  int nSlices = 8;
  int sliceH = h / nSlices; // 40 portrait, 30 landscape

  shot.setColorDepth(8);
  for (;;)
  {
    shot.createSprite(w, sliceH);
    if (shot.created() || nSlices >= 16) break;
    nSlices *= 2;
    sliceH = h / nSlices;
  }
  if (!shot.created())
  {
    Serial.printf("[ui] shot sprite %dx%d alloc failed (free %u, max %u)\n",
                  w, sliceH, ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    g_shotRot = -1;
    return false;
  }

  uint8_t bmpHeader[54] = {0};
  uint32_t fileSize = 1078 + w * h;
  uint32_t offBits = 1078;
  uint32_t dibHeaderSize = 40;
  int32_t width = w;
  int32_t height = h; // positive height for bottom-up order
  uint16_t planes = 1;
  uint16_t bitCount = 8;
  uint32_t compression = 0; // BI_RGB
  uint32_t imageSize = w * h;

  // BITMAPFILEHEADER (14 bytes)
  bmpHeader[0] = 'B';
  bmpHeader[1] = 'M';
  bmpHeader[2] = (uint8_t)(fileSize & 0xFF);
  bmpHeader[3] = (uint8_t)((fileSize >> 8) & 0xFF);
  bmpHeader[4] = (uint8_t)((fileSize >> 16) & 0xFF);
  bmpHeader[5] = (uint8_t)((fileSize >> 24) & 0xFF);
  bmpHeader[10] = (uint8_t)(offBits & 0xFF);
  bmpHeader[11] = (uint8_t)((offBits >> 8) & 0xFF);
  bmpHeader[12] = (uint8_t)((offBits >> 16) & 0xFF);
  bmpHeader[13] = (uint8_t)((offBits >> 24) & 0xFF);

  // BITMAPINFOHEADER (40 bytes)
  bmpHeader[14] = (uint8_t)(dibHeaderSize & 0xFF);
  bmpHeader[15] = (uint8_t)((dibHeaderSize >> 8) & 0xFF);
  bmpHeader[16] = (uint8_t)((dibHeaderSize >> 16) & 0xFF);
  bmpHeader[17] = (uint8_t)((dibHeaderSize >> 24) & 0xFF);

  bmpHeader[18] = (uint8_t)(width & 0xFF);
  bmpHeader[19] = (uint8_t)((width >> 8) & 0xFF);
  bmpHeader[20] = (uint8_t)((width >> 16) & 0xFF);
  bmpHeader[21] = (uint8_t)((width >> 24) & 0xFF);

  bmpHeader[22] = (uint8_t)(height & 0xFF);
  bmpHeader[23] = (uint8_t)((height >> 8) & 0xFF);
  bmpHeader[24] = (uint8_t)((height >> 16) & 0xFF);
  bmpHeader[25] = (uint8_t)((height >> 24) & 0xFF);

  bmpHeader[26] = (uint8_t)(planes & 0xFF);
  bmpHeader[27] = (uint8_t)((planes >> 8) & 0xFF);
  bmpHeader[28] = (uint8_t)(bitCount & 0xFF);
  bmpHeader[29] = (uint8_t)((bitCount >> 8) & 0xFF);
  bmpHeader[30] = (uint8_t)(compression & 0xFF);
  bmpHeader[34] = (uint8_t)(imageSize & 0xFF);
  bmpHeader[35] = (uint8_t)((imageSize >> 8) & 0xFF);
  bmpHeader[36] = (uint8_t)((imageSize >> 16) & 0xFF);
  bmpHeader[37] = (uint8_t)((imageSize >> 24) & 0xFF);
  bmpHeader[46] = 0x00;
  bmpHeader[47] = 0x01; // 256 colors

  client.write(bmpHeader, sizeof(bmpHeader));
  client.flush();

  // Send the palette in small chunks to keep the capture off the loop task's stack.
  uint8_t palette[128];
  for (int base = 0; base < 256; base += 32)
  {
    for (int j = 0; j < 32; j++)
    {
      const int i = base + j;
      uint8_t r = (i >> 5) & 7;
      uint8_t g = (i >> 2) & 7;
      uint8_t b = i & 3;
      palette[j * 4 + 0] = (uint8_t)(b * 255 / 3);
      palette[j * 4 + 1] = (uint8_t)(g * 255 / 7);
      palette[j * 4 + 2] = (uint8_t)(r * 255 / 7);
      palette[j * 4 + 3] = 0;
    }
    client.write(palette, sizeof(palette));
  }
  client.flush();

  int targetScr = (screenIdx >= 0 && screenIdx < SCR_COUNT)
                      ? screenIdx
                      : (currentDisplayDriver ? currentDisplayDriver->current_cyclic_screen : 0);
  if (targetScr < 0 || targetScr >= SCR_COUNT)
    targetScr = 0;
  g_shotTargetScr = targetScr;

  // Freeze the mine values for the whole capture: slices are rendered one at
  // a time with network writes between them, and the monitor task updates
  // lastMine every second, so a widget spanning two slices could otherwise
  // show the top of one hashrate and the bottom of the next.
  MineV shotMine;
  bool shotHaveMine;
  {
    std::lock_guard<std::mutex> lock(g_displayMutex);
    // lastMine is only refreshed while the panel shows MINE; if it's older
    // than 0.3 s (panel on ODDS, or a block just landed after the last tick) capture a fresh one so the toast, guesses
    // and round lines are current.
    shotHaveMine = haveMine && (millis() - lastMineMs) < 300UL;
    if (shotHaveMine)
      shotMine = lastMine;
    else
    {
      fillMine(shotMine, getCurrentHashRate(0), shares);
      shotHaveMine = true;
    }
  }

  auto renderSlice = [&](int yOff) {
    std::lock_guard<std::mutex> lock(g_displayMutex);
    g_shotYOffset = yOff;
    shotOn = true;
    shot.fillSprite(C_BG);
    if (g_onb)
    {
      paintOnboarding(); // the panel is showing an onboarding step: capture that
      shotOn = false;
      return;
    }
    if (screenIdx == 9 || screenIdx == 10)
    { // dev: preview the boot splash / Wi-Fi setup page without rebooting
      if (screenIdx == 9)
        paintLoading(shot);
      else
        paintSetup(shot);
      shotOn = false;
      return;
    }
    ensureChrome(targetScr);
    if (targetScr == SCR_MINE)
    {
      // Reuse the frozen snapshot instead of making another copy on the stack.
      MineV &m = shotMine;
      if (!shotHaveMine)
      {
        uint32_t nowSec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
        uint32_t blkSec = (g_blockStartTimeSec > 0 && nowSec >= g_blockStartTimeSec) ? (nowSec - g_blockStartTimeSec) : 0;
        fillMine(m, getCurrentHashRate(0), shares, blkSec, (double)g_currentBlockHashes);
      }
      m.hdr = liveHeader(getTime());
      paintMine(m);
      gaugeDraw(out(), gaugeShown > 0.0f ? gaugeShown : 0.84f);
      roundRingDraw(out(), roundShown > 0.001f ? roundShown : roundFill(getCurrentHashRate(0).toFloat()), winnerZeros());
    }
#if CYD_WORLD_SCREEN
    else
    {
      WorldV w;
      w.hdr = liveHeader(getTime());
      fillWorld(w, getCurrentHashRate(0).toFloat(), String(bitcoin_price), gData.halfHourFee);
      paintWorld(w);
    }
#endif
    if (g_hudVisible || screenIdx == 11)
    {
      drawHudOverlay();
    }
    shotOn = false;
  };

  // Stream slices bottom-up for BMP
  for (int s = nSlices - 1; s >= 0; s--)
  {
    renderSlice(s * sliceH);
    const uint8_t *pixels = (const uint8_t *)shot.getPointer();
    for (int y = sliceH - 1; y >= 0; y--)
    {
      client.write(pixels + y * w, w);
      client.flush();
      if ((y & 7) == 0)
      {
        vTaskDelay(1); // yield to Wi-Fi / lwIP task
      }
    }
    vTaskDelay(2);
  }

  shot.deleteSprite();
  g_shotYOffset = 0;
  g_shotRot = -1;
  return true;
}

CyclicScreenFunction esp32_2432S028RCyclicScreens[] = {
    esp32_2432S028R_MinerScreen
#if CYD_WORLD_SCREEN
    , esp32_2432S028R_WorldScreen
#endif
};

DisplayDriver esp32_2432S028RDriver = {
    esp32_2432S028R_Init,
    esp32_2432S028R_AlternateScreenState,
    esp32_2432S028R_AlternateRotation,
    esp32_2432S028R_LoadingScreen,
    esp32_2432S028R_SetupScreen,
    esp32_2432S028RCyclicScreens,
    esp32_2432S028R_AnimateCurrentScreen,
    esp32_2432S028R_DoLedStuff,
    SCREENS_ARRAY_SIZE(esp32_2432S028RCyclicScreens),
    0,
    WIDTH,
    HEIGHT};
#endif
