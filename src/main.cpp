// Dice Shaker for the M5Stack Cardputer (ESP32-S3)
//
// Pick a die type and how many to throw, then roll with Enter / Space
// (or give the Cardputer a shake on units that have an IMU).
// Randomness comes from the ESP32 hardware RNG (esp_random()).

#include <M5Cardputer.h>
#include <esp_random.h>
#include <algorithm>

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

struct DieType {
  uint8_t sides;
  const char *name;
  char hotkey;      // letter shortcut
  uint16_t color;   // body colour (RGB565)
  uint8_t shape;    // polygon corner count, 0 = rounded square
};

static const DieType DICE[] = {
    {4,   "d4",   'q', 0xF9A6 /* coral  */, 3},
    {6,   "d6",   'w', 0xFFFF /* ivory  */, 0},
    {8,   "d8",   'e', 0x4E7F /* sky    */, 4},
    {10,  "d10",  'r', 0x9E6D /* sage   */, 5},
    {12,  "d12",  't', 0xC2FF /* lilac  */, 5},
    {20,  "d20",  'y', 0xFE60 /* gold   */, 6},
    {100, "d100", 'u', 0xFBF7 /* pink   */, 17},  // near-circle, like a zocchihedron
};
static const int NUM_TYPES = sizeof(DICE) / sizeof(DICE[0]);

static const int MAX_DICE = 9;
static const int SCREEN_W = 240;
static const int SCREEN_H = 135;
static const int HEADER_H = 18;
static const int FOOTER_H = 18;

static const uint16_t BG_COLOR     = 0x1082;  // near-black blue
static const uint16_t HEADER_COLOR = 0x2124;
static const uint16_t TEXT_DIM     = 0x8410;
static const uint16_t TEXT_HELP    = 0xC618;  // light grey, easier to read
static const uint16_t HI_COLOR     = 0x07E0;  // max roll
static const uint16_t LO_COLOR     = 0xF800;  // natural 1

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

// No parent passed here: M5Cardputer.Display is a reference that is not bound
// yet during static initialisation, so the display is given at push time.
M5Canvas canvas;

static int typeIndex = 5;  // start on d20
static int diceCount = 2;
static int values[MAX_DICE];
static int8_t jitterX[MAX_DICE], jitterY[MAX_DICE];
static int rolledValues[MAX_DICE];  // values in the order they were rolled
static bool sorted = false;         // true while showing values ascending
static bool hasRolled = false;
static bool muted = false;

static bool rolling = false;
static int rollFrame = 0;
static uint32_t nextFrameAt = 0;
static const int ROLL_FRAMES = 16;

static bool imuAvailable = false;
static uint32_t lastShakeAt = 0;

// ---------------------------------------------------------------------------
// Randomness
// ---------------------------------------------------------------------------

// Uniform integer in [1, sides] from the hardware RNG, without modulo bias.
static int rollDie(uint32_t sides) {
  const uint32_t limit = UINT32_MAX - (UINT32_MAX % sides);
  uint32_t r;
  do {
    r = esp_random();
  } while (r >= limit);
  return (int)(r % sides) + 1;
}

static int8_t randJitter(int range) {
  return (int8_t)((int)(esp_random() % (2 * range + 1)) - range);
}

// ---------------------------------------------------------------------------
// Sound
// ---------------------------------------------------------------------------

static void click(int freq, int ms) {
  if (!muted) M5Cardputer.Speaker.tone(freq, ms);
}

static void rattle() {
  // Short noisy click, pitch varies so it sounds like dice on a table.
  click(1800 + (esp_random() % 1800), 8);
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

static uint16_t darker(uint16_t c) {
  uint8_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
  return ((r * 5 / 8) << 11) | ((g * 5 / 8) << 5) | (b * 5 / 8);
}

// Regular polygon centred on (cx, cy), radius r, `corners` vertices, filled
// as a triangle fan. One vertex points up.
static void fillPolygon(int cx, int cy, int r, int corners, uint16_t color) {
  float a0 = -PI / 2;
  float step = 2 * PI / corners;
  for (int i = 0; i < corners; i++) {
    float a1 = a0 + step * i, a2 = a0 + step * (i + 1);
    canvas.fillTriangle(cx, cy, cx + r * cosf(a1), cy + r * sinf(a1),
                        cx + r * cosf(a2), cy + r * sinf(a2), color);
  }
}

static void drawPolygonOutline(int cx, int cy, int r, int corners, uint16_t color) {
  float a0 = -PI / 2;
  float step = 2 * PI / corners;
  for (int i = 0; i < corners; i++) {
    float a1 = a0 + step * i, a2 = a0 + step * (i + 1);
    canvas.drawLine(cx + r * cosf(a1), cy + r * sinf(a1), cx + r * cosf(a2),
                    cy + r * sinf(a2), color);
  }
}

static void drawPips(int x, int y, int s, int value, uint16_t color) {
  // Pip grid positions in thirds of the face.
  const int pr = max(2, s / 11);
  const int lo = x + s / 4, mid = x + s / 2, hi = x + s - s / 4;
  const int top = y + s / 4, ctr = y + s / 2, bot = y + s - s / 4;
  auto pip = [&](int px, int py) { canvas.fillCircle(px, py, pr, color); };

  if (value % 2 == 1) pip(mid, ctr);
  if (value >= 2) { pip(lo, top); pip(hi, bot); }
  if (value >= 4) { pip(hi, top); pip(lo, bot); }
  if (value == 6) { pip(lo, ctr); pip(hi, ctr); }
}

static void drawDie(int x, int y, int s, int value, const DieType &d, bool settled) {
  const int cx = x + s / 2, cy = y + s / 2;
  uint16_t body = d.color;
  uint16_t edge = darker(body);
  uint16_t ink = BG_COLOR;

  // Highlight crits once the dice have stopped.
  if (settled && d.sides > 2) {
    if (value == d.sides) edge = HI_COLOR;
    else if (value == 1) edge = LO_COLOR;
  }

  // Drop shadow
  if (d.shape == 0) {
    canvas.fillRoundRect(x + 2, y + 2, s, s, s / 6, 0x0000);
    canvas.fillRoundRect(x, y, s, s, s / 6, edge);
    canvas.fillRoundRect(x + 2, y + 2, s - 4, s - 4, s / 7, body);
  } else {
    int r = s / 2 + (d.shape == 3 ? 4 : 1);  // triangles look small, bump them
    int ocy = cy + (d.shape == 3 ? s / 8 : 0);  // centre triangle visually
    fillPolygon(cx + 2, ocy + 2, r, d.shape, 0x0000);
    fillPolygon(cx, ocy, r, d.shape, edge);
    fillPolygon(cx, ocy, r - 3, d.shape, body);
    drawPolygonOutline(cx, ocy, r - 3, d.shape, edge);
  }

  if (d.sides == 6) {
    drawPips(x, y, s, value, ink);
    return;
  }

  // Number face
  char buf[5];
  snprintf(buf, sizeof(buf), "%d", value);
  int len = strlen(buf);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(ink);
  if (s >= 40 && len <= 2) canvas.setFont(&fonts::Font4);
  else if (s >= 28) canvas.setFont(&fonts::Font2);
  else canvas.setFont(&fonts::Font0);
  int ty = cy + (d.shape == 3 ? s / 6 : 1);
  canvas.drawString(buf, cx, ty);
  // Underline 6 and 9 so they are distinguishable on number dice
  if (settled && (value == 6 || value == 9) && d.sides >= 8 && len == 1) {
    int w = canvas.textWidth(buf);
    int fh = canvas.fontHeight();
    canvas.drawFastHLine(cx - w / 2, ty + fh / 2 - 1, w, ink);
  }
}

static int total() {
  int t = 0;
  for (int i = 0; i < diceCount; i++) t += values[i];
  return t;
}

static void render() {
  const DieType &d = DICE[typeIndex];
  canvas.fillScreen(BG_COLOR);

  // ---- Header: "3 x d20" on the left, total on the right ----
  canvas.fillRect(0, 0, SCREEN_W, HEADER_H, HEADER_COLOR);
  canvas.setFont(&fonts::Font2);
  canvas.setTextDatum(middle_left);
  canvas.setTextColor(d.color);
  char hdr[24];
  snprintf(hdr, sizeof(hdr), "%dx %s", diceCount, d.name);
  canvas.drawString(hdr, 4, HEADER_H / 2);

  // Status flags, same size as the rest of the header, placed after the
  // die label so they never overlap it.
  int ix = 4 + canvas.textWidth(hdr) + 10;
  if (muted) {
    canvas.setTextColor(LO_COLOR);
    canvas.drawString("MUTE", ix, HEADER_H / 2);
    ix += canvas.textWidth("MUTE") + 8;
  }
  if (imuAvailable) {
    canvas.setTextColor(TEXT_HELP);
    canvas.drawString("SHAKE", ix, HEADER_H / 2);
  }

  if (hasRolled || rolling) {
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(middle_right);
    canvas.setTextColor(rolling ? TEXT_DIM : TFT_WHITE);
    char tbuf[16];
    if (rolling) snprintf(tbuf, sizeof(tbuf), "...");
    else snprintf(tbuf, sizeof(tbuf), "Total %d", total());
    canvas.drawString(tbuf, SCREEN_W - 4, HEADER_H / 2);
  }

  // ---- Dice grid ----
  const int areaY = HEADER_H;
  const int areaH = SCREEN_H - HEADER_H - FOOTER_H;
  const int rows = diceCount > 5 ? 2 : 1;
  const int perRow = (diceCount + rows - 1) / rows;
  const int gap = 8;
  int s = min((SCREEN_W - (perRow + 1) * gap) / perRow,
              (areaH - (rows + 1) * 6) / rows);
  s = min(s, 56);

  if (!hasRolled && !rolling) {
    canvas.setFont(&fonts::Font2);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(TEXT_DIM);
    canvas.drawString("Press Enter to roll", SCREEN_W / 2, areaY + areaH / 2);
  } else {
    int idx = 0;
    for (int row = 0; row < rows; row++) {
      int inRow = min(perRow, diceCount - idx);
      int rowW = inRow * s + (inRow - 1) * gap;
      int x0 = (SCREEN_W - rowW) / 2;
      int rowsH = rows * s + (rows - 1) * 6;
      int y = areaY + (areaH - rowsH) / 2 + row * (s + 6);
      for (int c = 0; c < inRow; c++, idx++) {
        int jx = rolling ? jitterX[idx] : 0;
        int jy = rolling ? jitterY[idx] : 0;
        drawDie(x0 + c * (s + gap) + jx, y + jy, s, values[idx], d, !rolling);
      }
    }
  }

  // ---- Footer key help ----
  // 16px font for readability; use the longest wording that fits the width.
  // Once dice are on the table, the sort key takes priority over mute.
  static const char *HELP_IDLE[] = {
      "ENT roll  ,/ die  ;. qty  M mute",
      "ENT roll ,/ die ;. qty M mute",
      "ENT roll ,/ die ;. qty",
  };
  static const char *HELP_ROLLED[] = {
      "ENT roll  S sort  ,/ die  ;. qty",
      "ENT roll S sort ,/ die ;. qty",
      "ENT roll  S sort  M mute",
      "ENT roll S sort",
  };
  const bool showSort = hasRolled && diceCount > 1;
  const char *const *helps = showSort ? HELP_ROLLED : HELP_IDLE;
  const int nHelps = showSort ? 4 : 3;
  canvas.fillRect(0, SCREEN_H - FOOTER_H, SCREEN_W, FOOTER_H, HEADER_COLOR);
  canvas.setFont(&fonts::Font2);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(TEXT_HELP);
  const char *help = helps[nHelps - 1];
  for (int i = 0; i < nHelps; i++) {
    if (canvas.textWidth(helps[i]) <= SCREEN_W - 4) { help = helps[i]; break; }
  }
  canvas.drawString(help, SCREEN_W / 2, SCREEN_H - FOOTER_H / 2);

  canvas.pushSprite(&M5Cardputer.Display, 0, 0);
}

// ---------------------------------------------------------------------------
// Rolling
// ---------------------------------------------------------------------------

static void startRoll() {
  rolling = true;
  rollFrame = 0;
  nextFrameAt = 0;
}

static void stepRoll() {
  if (!rolling || millis() < nextFrameAt) return;

  const DieType &d = DICE[typeIndex];
  for (int i = 0; i < diceCount; i++) {
    values[i] = rollDie(d.sides);
    int amp = max(1, 4 - rollFrame / 4);
    jitterX[i] = randJitter(amp);
    jitterY[i] = randJitter(amp);
  }
  rattle();
  rollFrame++;

  if (rollFrame >= ROLL_FRAMES) {
    // Final values are the last ones generated above.
    rolling = false;
    hasRolled = true;
    sorted = false;
    memcpy(rolledValues, values, sizeof(values));
    click(880, 40);
    Serial.printf("Rolled %dx%s:", diceCount, d.name);
    for (int i = 0; i < diceCount; i++) Serial.printf(" %d", values[i]);
    Serial.printf("  total=%d\n", total());
  } else {
    // Ease out: frames get slower as the dice settle.
    nextFrameAt = millis() + 25 + rollFrame * rollFrame / 2;
  }
  render();
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

static void setType(int i) {
  typeIndex = (i + NUM_TYPES) % NUM_TYPES;
  hasRolled = false;
  click(1200, 15);
}

static void setCount(int n) {
  diceCount = constrain(n, 1, MAX_DICE);
  hasRolled = false;
  click(1000, 15);
}

// Toggle between ascending order and the order the dice were rolled in.
static void toggleSort() {
  if (!hasRolled || diceCount < 2) return;
  sorted = !sorted;
  memcpy(values, rolledValues, sizeof(values));
  if (sorted) std::sort(values, values + diceCount);
  click(sorted ? 1400 : 1100, 20);
}

static void handleKeyboard() {
  if (!M5Cardputer.Keyboard.isChange() || !M5Cardputer.Keyboard.isPressed()) return;

  Keyboard_Class::KeysState st = M5Cardputer.Keyboard.keysState();
  bool changed = false;

  if (st.enter) {
    startRoll();
    return;
  }

  for (char ch : st.word) {
    char c = tolower(ch);
    if (c == ' ') { startRoll(); return; }
    if (rolling) continue;

    if (c >= '1' && c <= '9') { setCount(c - '0'); changed = true; continue; }
    switch (c) {
      case ',': setType(typeIndex - 1); changed = true; break;  // left
      case '/': setType(typeIndex + 1); changed = true; break;  // right
      case ';': setCount(diceCount + 1); changed = true; break;  // up
      case '.': setCount(diceCount - 1); changed = true; break;  // down
      case 's': toggleSort(); changed = true; break;
      case 'm':
        muted = !muted;
        if (!muted) click(1500, 30);
        changed = true;
        break;
      default:
        for (int i = 0; i < NUM_TYPES; i++) {
          if (DICE[i].hotkey == c) { setType(i); changed = true; }
        }
        break;
    }
  }
  if (changed) render();
}

static void handleShake() {
  if (!imuAvailable || rolling) return;
  if (!M5.Imu.update()) return;

  auto data = M5.Imu.getImuData();
  float ax = data.accel.x, ay = data.accel.y, az = data.accel.z;
  float mag = sqrtf(ax * ax + ay * ay + az * az);

  // At rest |a| ~= 1g. A brisk shake pushes it well past that.
  if (fabsf(mag - 1.0f) > 1.2f && millis() - lastShakeAt > 800) {
    lastShakeAt = millis();
    startRoll();
  }
}

// ---------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------

void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg, true);  // true = enable keyboard
  Serial.begin(115200);

  // Recent M5GFX already starts the Cardputer panel in landscape; older
  // versions start in portrait and need rotation 1.
  if (M5Cardputer.Display.width() < M5Cardputer.Display.height()) {
    M5Cardputer.Display.setRotation(1);
  }
  M5Cardputer.Display.setBrightness(120);
  M5Cardputer.Speaker.setVolume(140);

  imuAvailable = M5.Imu.isEnabled();

  canvas.setColorDepth(16);
  canvas.createSprite(SCREEN_W, SCREEN_H);

  for (int i = 0; i < MAX_DICE; i++) values[i] = 1;
  render();
}

void loop() {
  M5Cardputer.update();
  handleKeyboard();
  handleShake();
  stepRoll();
  delay(5);
}
