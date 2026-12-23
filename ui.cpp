#include "ui.h"
#include <time.h>
#include "fonts.h"
#include "models.h"

#define RGB(r, g, b) (uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3))
static const uint16_t BG = RGB(0, 0, 0), TEXT = RGB(255, 255, 255), DIM = RGB(158, 166, 182), CARD = RGB(24, 27, 36), CARD_HI = RGB(44, 49, 64), TRACK = RGB(44, 49, 62),
                      YELLOW = RGB(255, 200, 40), GREEN = RGB(70, 220, 120), RED = RGB(255, 90, 80), ORANGE = RGB(255, 150, 50);

// The SmallTV's case hides the bottom ~12 rows, so nothing is drawn below y = 222.
static const int CARD_Y = 181, CARD_H = 41;

static const int SLOTS = 13;
static uint32_t drawn[SLOTS];      // what each piece last showed; unchanged pieces aren't redrawn
static int mode = -1;
bool uiClock12 = false;

struct Text { const Font *f; const char *s; int x, base; uint16_t color; };
struct Box { int x, y, w, h; uint16_t bg = BG; int radius = 0; int split = 0; uint16_t bgL = 0, textL = 0;
  bool glow = false; int heat = -1; };   // glow: lighter at the top. heat: 0-100 bar along the bottom

static uint16_t mix(uint16_t a, uint16_t b, int n, int d) {
  int r = ((a >> 11) * (d - n) + (b >> 11) * n) / d;
  int g = (((a >> 5) & 63) * (d - n) + ((b >> 5) & 63) * n) / d;
  int l = ((a & 31) * (d - n) + (b & 31) * n) / d;
  return r << 11 | g << 5 | l;
}
static Glyph glyphOf(const Font *f, char ch) {
  uint8_t c = ch;
  Glyph g;
  if (c < f->first || c > f->last) c = f->first;
  memcpy_P(&g, f->glyphs + (c - f->first), sizeof g);
  return g;
}
static int widthOf(const Font *f, const char *s) {
  int w = 0;
  while (*s) w += glyphOf(f, *s++).adv;
  return w;
}
// Rounds the box corners that fall on row j, blending into the black background.
static void roundRow(uint16_t *row, int w, int h, int j, int r) {
  int e = j < r ? j : h - 1 - j;
  if (e < r) {
    for (int i = 0; i < r; i++) {
      int in = 0;                              // 4x4 samples of the rounded corner, in 1/8 pixels
      for (int v = 1; v < 8; v += 2)
        for (int u = 1; u < 8; u += 2) {
          int dx = 8 * (r - i) - u, dy = 8 * (r - e) - v;
          in += dx * dx + dy * dy <= 64 * r * r;
        }
      row[i] = mix(BG, row[i], in, 16);
      row[w - 1 - i] = mix(BG, row[w - 1 - i], in, 16);
    }
  }
}
// Builds a box one row at a time, so antialiased text needs no framebuffer and never flickers.
static void draw(const Box &b, const Text *t, int n) {
  uint16_t row[240];
  for (int j = 0; j < b.h; j++) {
    uint16_t bg = b.glow ? mix(CARD_HI, b.bg, j, b.h) : b.bg;
    for (int i = 0; i < b.w; i++) row[i] = i < b.split ? b.bgL : bg;
    if (b.heat >= 0 && j >= b.h - 6 && j < b.h - 3) {
      int len = b.w - 16, on = len * b.heat / 100;
      for (int i = 0; i < len; i++) row[8 + i] = i < on ? mix(RED, YELLOW, i, len) : TRACK;
    }
    for (int k = 0; k < n; k++) {
      int x = t[k].x;
      for (const char *s = t[k].s; *s; s++) {
        Glyph g = glyphOf(t[k].f, *s);
        int gy = j - t[k].base - g.y;
        if (gy >= 0 && gy < g.h) {
          for (int i = 0, at = gy * g.w; i < g.w; i++, at++) {
            int px = x + g.x + i;
            int a = (pgm_read_byte(t[k].f->bits + g.at + (at >> 2)) >> (6 - 2 * (at & 3))) & 3;
            if (a && px >= 0 && px < b.w) row[px] = mix(row[px], px < b.split ? b.textL : t[k].color, a, 3);
          }
        }
        x += g.adv;
      }
    }
    roundRow(row, b.w, b.h, j, b.radius);
    panelRow(b.x, b.y + j, b.w, row);
  }
}
static bool changed(int slot, const char *s, uint32_t extra = 0) {
  uint32_t h = 2166136261u ^ (extra * 2654435761u);
  while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
  if (!h) h = 1;
  if (drawn[slot] == h) return false;
  drawn[slot] = h;
  return true;
}
static void shorten(const Font *f, char *t, size_t cap, int w) {
  if (widthOf(f, t) <= w) return;
  size_t n = strlen(t);
  if (n > cap - 4) n = cap - 4;
  do { strcpy(t + n, "..."); } while (widthOf(f, t) > w && n-- > 0);
}
enum Align { L, C, R };
static void line(int slot, int x, int y, int w, int h, int base, const Font *f, const char *s, uint16_t color, Align a = L) {
  if (!changed(slot, s, color)) return;
  char t[72];
  strlcpy(t, s, sizeof t);
  shorten(f, t, sizeof t, w);
  int tw = widthOf(f, t);
  Text tx{f, t, a == L ? 0 : a == C ? (w - tw) / 2 : w - tw, base, color};
  Box b{x, y, w, h};
  draw(b, &tx, 1);
}
static void card(int slot, int x, int w, const char *label, const char *value, uint16_t color, int heat = -1) {
  if (!changed(slot, value, color * 128u + heat)) return;
  char v[24];
  strlcpy(v, value, sizeof v);
  const Font *f = widthOf(&FontM, v) <= w - 12 ? &FontM : &FontS;
  shorten(f, v, sizeof v, w - 12);
  Text t[2] = {{&FontS, label, 8, 14, DIM}, {f, v, 8, heat >= 0 ? 32 : 33, color}};
  Box b{x, CARD_Y, w, CARD_H, CARD, 8};
  b.glow = true;
  b.heat = heat;
  draw(b, t, 2);
}
static uint16_t lifted(uint16_t c) {               // keep dark filament visible on a dark background
  for (int i = 0; i < 6 && (c >> 11) * 2 + (c >> 5 & 63) * 3 + (c & 31) < 110; i++) c = mix(c, TEXT, 1, 6);
  return c;
}
// The colours loaded in the printer, up to 4, as little spools.
static void spoolCard(int slot, int x, int w, const PrinterState &s) {
  uint16_t col[4]; int n = 0;
  for (int unit = 0; unit < 256 && n < 4; unit++)
    for (int tray = 0; tray < 4 && n < 4; tray++)
      for (const PrinterState::Spool &p : s.spools)
        if (p.known && p.unit == unit && p.tray == tray) { if (n < 4) col[n++] = lifted(p.color); break; }
  char key[32];
  snprintf(key, sizeof key, "%d %x %x %x %x", n + 8 * s.humidity, n > 0 ? col[0] : 0, n > 1 ? col[1] : 0, n > 2 ? col[2] : 0, n > 3 ? col[3] : 0);
  if (!changed(slot, key)) return;
  uint16_t row[120];
  char wet[8] = "";                                // AMS humidity: green is dry, orange wants new desiccant
  if (s.humidity) snprintf(wet, sizeof wet, "%d%%", s.humidity);
  uint16_t wc = s.humidity < 40 ? GREEN : s.humidity < 60 ? YELLOW : ORANGE;
  Text t[3] = {{&FontS, s.humidity ? "AMS" : "Filament", 8, 14, DIM}, {&FontM, n ? "" : "--", 8, 33, TEXT}, {&FontS, wet, w - 8 - widthOf(&FontS, wet), 14, wc}};
  Box b{x, CARD_Y, w, CARD_H, CARD, 8};
  b.glow = true;
  draw(b, t, 3);
  for (int j = 0; j < 15; j++) {
    uint16_t bg = mix(CARD_HI, CARD, 21 + j, CARD_H);
    for (int i = 0; i < w - 16; i++) row[i] = bg;
    for (int k = 0; k < n; k++)
      for (int i = 0; i < 15; i++) {
        int in = 0, hole = 0;
        for (int v = 1; v < 8; v += 2)
          for (int u = 1; u < 8; u += 2) {
            int dx = 8 * i + u - 60, dy = 8 * j + v - 60, d = dx * dx + dy * dy;
            in += d <= 58 * 58;
            hole += d <= 18 * 18;
          }
        row[k * 19 + i] = mix(mix(bg, col[k], in, 16), CARD, hole, 16);
      }
    panelRow(x + 8, CARD_Y + 21 + j, w - 16, row);
  }
}
// Status label in a softly tinted capsule at the top right.
static void pill(int slot, const char *label, uint16_t c) {
  if (!changed(slot, label, c)) return;
  int w = widthOf(&FontM, label) + 20, x = 230 - w;
  panelFill(104, 4, x - 104, 26, BG);
  Text t{&FontM, label, 10, 19, c};
  Box b{x, 4, w, 26, mix(BG, c, 1, 5), 13};
  draw(b, &t, 1);
}
// Long names glide past instead of being cut off.
static void jobName(int slot, const char *s, uint16_t color) {
  int w = widthOf(&FontM, s), shift = 0, loop = w + 40;
  if (w > 220) {
    int t = millis() / 45 % (loop + 50);           // waits a moment before each lap
    shift = t < 50 ? 0 : t - 50;
  }
  if (!changed(slot, s, color * 1024u + shift)) return;
  Text t[2] = {{&FontM, s, -shift, 17, color}, {&FontM, s, loop - shift, 17, color}};
  Box b{10, 35, 220, 24};
  draw(b, t, w > 220 ? 2 : 1);
}
// Rounded bar with a colour ramp and, while printing, a light that runs along it.
static void progress(int slot, int x, int y, int w, int pct, uint16_t c, bool moving) {
  const int h = 8, r = h / 2;
  int fill = pct ? max(h, w * pct / 100) : 0, shine = moving ? (int)(millis() / 12 % (w + 140)) - 20 : -100;
  if (shine > fill + 20) shine = -100;
  char key[24];
  snprintf(key, sizeof key, "%d %d", fill, shine);
  if (!changed(slot, key, c)) return;
  uint16_t row[240], from = mix(c, RGB(120, 40, 30), 2, 5);
  if (c == GREEN) from = RGB(30, 150, 130);
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i++) {
      row[i] = TRACK;
      if (i >= fill) continue;
      uint16_t p = mix(from, c, i, fill);
      int d = abs(i - shine);
      if (d < 16) p = mix(p, TEXT, 16 - d, 28);
      int in = 16;
      if (i >= fill - r) {                         // rounded leading edge
        in = 0;
        int e = i - (fill - r);
        for (int v = 1; v < 8; v += 2)
          for (int u = 1; u < 8; u += 2) { int dx = 8 * e + u, dy = 8 * j + v - 8 * r; in += dx * dx + dy * dy <= 64 * r * r; }
      }
      row[i] = mix(TRACK, p, in, 16);
    }
    roundRow(row, w, h, j, r);
    panelRow(x, y + j, w, row);
  }
}
static void span(uint16_t *row, int x, int w, uint16_t c) {
  for (int i = max(x, 0); i < x + w && i < PIC_W; i++) row[i] = c;
}
// The printer at work: the head sweeps, and the object grows to the real progress in the real
// filament colour. On enclosed printers the bed sinks, on A-series ones the gantry climbs.
static void printer(int slot, int x, int y, const Icon *p, const PrinterState *s, int pct) {
  bool busy = s && s->active(), moving = s && !strcmp(s->gcode, "RUNNING");
  bool failed = s && !strcmp(s->gcode, "FAILED"), won = s && !strcmp(s->gcode, "FINISH");
  uint16_t fil = YELLOW;
  if (s && s->printColorKnown) fil = s->printColor;
  fil = lifted(fil);
  if (failed) fil = mix(fil, TRACK, 3, 5);
  int tall = min(OBJ_H, p->plate - p->tip), high = (tall * pct + 50) / 100;
  int plate = p->slinger || !busy ? p->plate : p->tip + 1 + high;
  int tip = p->slinger ? (busy ? plate - high - 1 : p->tip) : p->tip;
  int step = moving ? millis() / 40 % 56 : 14;
  int hx = p->cx - 14 + (step < 28 ? step : 56 - step);
  int tick = won ? millis() / 150 % 24 : moving ? millis() / 80 % 3 : 0;
  char key[48];
  snprintf(key, sizeof key, "%p %d %d %d %d %d %d", (const void *)p, plate, tip, hx, high, fil, tick);
  if (!changed(slot, key)) return;

  const uint16_t metal = RGB(184, 194, 214), rail = RGB(117, 128, 150), hot = RGB(84, 204, 235), ghost = RGB(52, 58, 76);
  uint16_t pal[16], row[PIC_W];
  memcpy_P(pal, p->pal, sizeof pal);
  const uint8_t *d = p->data;
  int run = 0, hw = p->heads > 1 ? 13 : 10;
  uint16_t c = 0;
  for (int j = 0; j < PIC_H; j++) {
    for (int i = 0; i < PIC_W; i++) {
      if (!run) {
        uint8_t v = pgm_read_byte(d++);
        c = pal[v >> 4];
        run = (v & 15) == 15 ? pgm_read_byte(d++) + 16 : (v & 15) + 1;
      }
      row[i] = c;
      run--;
    }
    int ry = tip - 14;
    if (j >= ry && j < ry + p->railH) span(row, p->railX, p->railW, rail);
    int up = plate - 1 - j;                          // rows above the plate
    if (up >= 0 && up < tall && (up < high || p->slinger)) {
      int oy = OBJ_H - 1 - up * OBJ_H / tall;
      uint16_t oc = up >= high ? ghost : up % 4 == 3 ? mix(fil, BG, 1, 4) : fil;
      for (int i = 0, at = oy * OBJ_W; i < OBJ_W; i++, at++) {
        int a = (pgm_read_byte(Object_b + (at >> 2)) >> (6 - 2 * (at & 3))) & 3;
        int px = p->cx - OBJ_W / 2 + i;
        if (a) row[px] = mix(row[px], oc, a, 3);
      }
    }
    if (j >= plate && j < plate + 3) span(row, p->cx - p->plateW / 2, p->plateW, metal);
    int t = tip - j;                                 // rows above the nozzle tip
    if (t >= 0 && t < 5) {
      for (int k = 0; k < p->heads; k++) {
        int nx = hx + (p->heads > 1 ? k * 10 - 5 : 0);
        span(row, nx - t * 3 / 4, t * 3 / 4 * 2 + 1, !t && moving && tick ? YELLOW : hot);
      }
    } else if (t >= 5 && t < 19) {
      int in = t == 5 || t == 18 ? 2 : t == 6 || t == 17 ? 1 : 0;
      span(row, hx - hw + in, 2 * (hw - in) + 1, metal);
      if (t == 10 || t == 11) span(row, hx - 4, 9, rail);
    }
    if (won) {
      static const int8_t star[6][2] = {{-27, 10}, {27, 6}, {-22, 30}, {24, 26}, {-30, 40}, {29, 38}};
      for (int k = 0; k < 6; k++) {
        int f = (tick + k * 4) % 24, size = f < 4 ? f : f < 8 ? 8 - f : 0, dy = abs(j - p->tip - star[k][1]);
        if (!size || dy > size) continue;
        int sx = p->cx + star[k][0];
        if (dy) span(row, sx, 1, k & 1 ? YELLOW : TEXT);
        else span(row, sx - size, 2 * size + 1, k & 1 ? YELLOW : TEXT);
      }
    }
    panelRow(x, y + j, PIC_W, row);
  }
}
static void setMode(int m) {
  if (mode == m) return;
  mode = m;
  memset(drawn, 0, sizeof drawn);
  panelFill(0, 0, 240, 240, BG);
}
void uiReset() { mode = -1; }

void uiMessage(const char *title, const char *l1, const char *l2, const char *l3) {
  setMode(0);
  line(0, 12, 44, 216, 34, 25, &FontL, title, YELLOW);
  line(1, 12, 90, 216, 26, 18, &FontM, l1, TEXT);
  line(2, 12, 118, 216, 26, 18, &FontM, l2, TEXT);
  line(3, 12, 146, 216, 26, 18, &FontM, l3, TEXT);
}

static void ascii(char *out, const char *in, size_t n) {   // fonts are ASCII only
  size_t i = 0;
  for (; *in && i < n - 1; in++) {
    uint8_t c = *in;
    if ((c & 0xC0) == 0x80) continue;
    out[i++] = c < 32 || c > 126 ? '?' : c;
  }
  out[i] = 0;
}

static void clockText(char *out, size_t n, time_t t, bool suffix) {
  tm *l = localtime(&t);
  int h = l->tm_hour;
  if (uiClock12) snprintf(out, n, "%d:%02d%s", h % 12 ? h % 12 : 12, l->tm_min, !suffix ? "" : h < 12 ? "am" : "pm");
  else snprintf(out, n, "%02d:%02d", h, l->tm_min);
}
void uiStatus(const PrinterState &s, bool online, long epoch) {
  bool job = s.showsJob();
  setMode(job ? 1 : 2);
  char b[72], clock[8] = "--:--", date[16] = "", eta[10] = "--:--";
  const char *ampm = "";
  time_t t = epoch;
  if (epoch) {
    clockText(clock, sizeof clock, t, false);
    if (uiClock12) ampm = localtime(&t)->tm_hour < 12 ? "am" : "pm";
    tm *l = localtime(&t);
    snprintf(date, sizeof date, "%.3s %d %.3s", &"SunMonTueWedThuFriSat"[l->tm_wday * 3], l->tm_mday, &"JanFebMarAprMayJunJulAugSepOctNovDec"[l->tm_mon * 3]);
  }
  // Printers report whole minutes, so only move the finish time for a real change.
  static long done = 0;
  long fresh = epoch + s.remain * 60L;
  if (!epoch || strcmp(s.gcode, "RUNNING")) done = 0;
  else if (!done || labs(fresh - done) >= 90) done = fresh;
  t = done;
  if (done) clockText(eta, sizeof eta, t, true);

  const char *label = "Idle"; uint16_t c = DIM;
  if (!strcmp(s.gcode, "RUNNING")) label = "Printing", c = YELLOW;
  else if (!strcmp(s.gcode, "PAUSE")) label = "Paused", c = ORANGE;
  else if (!job) label = "Idle";
  else if (!strcmp(s.gcode, "FINISH")) label = "Finished", c = GREEN;
  else if (!strcmp(s.gcode, "FAILED")) label = s.cancelled ? "Cancelled" : "Failed", c = s.cancelled ? ORANGE : RED;
  else if (s.active()) label = "Preparing", c = YELLOW;
  if (!online) label = "Offline", c = RED;

  if (changed(0, clock, *ampm)) {
    Text tx[2] = {{&FontL, clock, 0, 22, TEXT}, {&FontS, ampm, widthOf(&FontL, clock) + 3, 22, DIM}};
    Box bx{10, 4, 92, 28};
    draw(bx, tx, 2);
  }
  if (job) pill(1, label, c);
  else line(1, 110, 4, 120, 28, 20, &FontS, date, DIM, R);

  char noz[8], bed[8];
  snprintf(noz, sizeof noz, "%d\x7F", constrain(s.nozzle, 0, 999));
  snprintf(bed, sizeof bed, "%d\x7F", constrain(s.bed, 0, 999));
  uint16_t nc = s.nozzleT ? ORANGE : TEXT, bc = s.bedT ? ORANGE : TEXT;
  int nh = s.nozzleT > 0 ? constrain(s.nozzle * 100 / s.nozzleT, 0, 100) : -1, bh = s.bedT > 0 ? constrain(s.bed * 100 / s.bedT, 0, 100) : -1;

  const Model *m = s.model > 0 && s.model <= MODEL_COUNT ? &MODELS[s.model - 1] : nullptr;
  const Icon *pic = m ? m->pic : UNKNOWN_PIC;
  if (!job) {
    const char *name = m ? m->name : "Printer";
    printer(2, (240 - PIC_W) / 2, 36, pic, nullptr, 100);
    int beat = millis() / 100 % 32;                // the status dot breathes slowly
    if (beat > 16) beat = 32 - beat;
    if (changed(3, name, c * 32u + beat)) {
      int w1 = widthOf(&FontM, name), w = w1 + 24 + widthOf(&FontM, label), x = (220 - w) / 2;
      uint16_t dot = online ? GREEN : RED;
      Text tx[3] = {{&FontM, name, x, 18, TEXT}, {&FontM, label, x + w1 + 24, 18, c}, {&FontL, ".", x + w1 + 8, 15, mix(BG, dot, 6 + beat, 22)}};
      Box bx{10, 149, 220, 26};
      draw(bx, tx, 3);
    }
    card(4, 10, 62, "Nozzle", noz, nc, nh);
    card(5, 78, 56, "Bed", bed, bc, bh);
    spoolCard(6, 140, 90, s);
    return;
  }

  bool note = s.message(b, sizeof b);              // "Heating the bed", "Filament ran out"...
  if (!note) ascii(b, s.job, sizeof b);
  jobName(12, b, note ? (s.problem() ? c : YELLOW) : TEXT);
  // Glide to a new value rather than jumping.
  static int shown = 0;
  if (shown < s.pct) shown += (s.pct - shown + 5) / 6;
  else shown = s.pct;
  snprintf(b, sizeof b, "%d", shown);
  const int rx = 142, rw = 92;                     // right-hand column
  if (changed(3, b)) {
    int w1 = widthOf(&FontXL, b), x = (rw - w1 - 2 - widthOf(&FontS, "%")) / 2;
    Text tx[2] = {{&FontXL, b, x, 37, TEXT}, {&FontS, "%", x + w1 + 2, 37, DIM}};
    Box bx{rx, 58, rw, 42};
    draw(bx, tx, 2);
  }
  printer(2, 6, 57, pic, &s, shown);
  progress(11, 10, 168, 220, shown, c, online && !strcmp(s.gcode, "RUNNING"));
  line(4, rx, 104, rw, 17, 13, &FontS, s.active() ? "Time left" : "", DIM, C);
  if (!s.active()) strcpy(b, !strcmp(s.gcode, "FINISH") ? "All done" : s.cancelled ? "Stopped" : "Check it");
  else if (s.remain >= 1440) snprintf(b, sizeof b, "%dd %dh", s.remain / 1440, s.remain / 60 % 24);
  else if (s.remain >= 60) snprintf(b, sizeof b, "%dh %dm", s.remain / 60, s.remain % 60);
  else snprintf(b, sizeof b, "%dm", s.remain);
  line(6, rx, 121, rw, 25, 20, s.active() && widthOf(&FontL, b) <= rw ? &FontL : &FontM, b, TEXT, C);
  snprintf(b, sizeof b, "Done %s", eta);
  if (widthOf(&FontS, b) > rw) snprintf(b, sizeof b, "at %s", eta);
  line(7, rx, 146, rw, 18, 13, &FontS, !strcmp(s.gcode, "RUNNING") ? b : "", DIM, C);
  snprintf(b, sizeof b, "%d/%d", s.layer, s.layers);
  card(8, 10, 92, "Layer", b, TEXT);
  card(9, 108, 61, "Nozzle", noz, nc, nh);
  card(10, 175, 55, "Bed", bed, bc, bh);
}
