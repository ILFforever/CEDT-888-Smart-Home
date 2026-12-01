// Step 1 item 5: Hub JPEG draw timing spike. NOT part of the firmware build.
// Flash with:  pio run -e spike_draw -t upload && pio device monitor
#include <Arduino.h>
#include "DisplayConfig.h"
#include "test_frames.h"

LGFX lcd;
LGFX_Sprite contentArea(&lcd), touchArea(&lcd), statusStrip(&lcd);

static const int VX = 51, VY = 58, VW = 448, VH = 336; // viewport (matches camera_view.h plan)
static const int N = 100;

struct Stat { uint32_t sum = 0, mx = 0; void add(uint32_t v) { sum += v; if (v > mx) mx = v; } };

static void report(const char *name, Stat &s) {
  Serial.printf("%-34s avg %4u ms  max %4u ms\n", name, (unsigned)(s.sum / N), (unsigned)s.mx);
}

static void tickStatic(const uint8_t *j, uint32_t len, int mode, Stat &draw, Stat &tick) {
  for (int i = 0; i < N; i++) {
    uint32_t t0 = millis();
    if (mode == 0) { // (a) auto-fit
      lcd.drawJpg(j, len, VX, VY, VW, VH, 0, 0, 0, 0, datum_t::middle_center);
    } else { // (b) 1.0 scale, centred
      lcd.drawJpg(j, len, VX, VY, VW, VH, 0, 0, 1.0f, 1.0f, datum_t::middle_center);
    }
    uint32_t t1 = millis();
    draw.add(t1 - t0);
    // rest of the simulated tick: status strip + touch column push
    statusStrip.pushSprite(&lcd, VX, 18);
    touchArea.pushSprite(&lcd, 0, 0, TFT_GREEN);
    tick.add(millis() - t0);
  }
}

static void heapLine(const char *tag) {
  Serial.printf("[heap %s] internal free %u, largest block %u, min-ever %u | psram free %u\n", tag,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)ESP.getFreePsram());
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  lcd.init();
  lcd.setRotation(2);
  contentArea.setColorDepth(8); contentArea.setPsram(true); contentArea.createSprite(800, 440);
  touchArea.setColorDepth(16);  touchArea.setPsram(true);  touchArea.createSprite(800, 480);
  touchArea.fillSprite(TFT_GREEN);
  statusStrip.setColorDepth(16); statusStrip.createSprite(448, 40); statusStrip.fillSprite(TFT_NAVY);
  lcd.fillScreen(TFT_WHITE);

  Serial.println("\n=== Hub JPEG draw timing (100 frames each) ===");
  heapLine("start");
  struct { const char *n; const uint8_t *d; uint32_t l; } src[] = {
    {"240x240", JPG_240_240, JPG_240_240_LEN}, {"320x240", JPG_320_240, JPG_320_240_LEN}};
  for (auto &s : src) {
    for (int mode = 0; mode < 2; mode++) {
      Stat draw, tick;
      tickStatic(s.d, s.l, mode, draw, tick);
      char nm[48];
      snprintf(nm, sizeof nm, "%s %s drawJpg", s.n, mode ? "1.0-scale" : "auto-fit");
      report(nm, draw);
      snprintf(nm, sizeof nm, "%s %s full tick", s.n, mode ? "1.0-scale" : "auto-fit");
      report(nm, tick);
    }
  }
  heapLine("after 800 draws");
  // fragmentation soak: 1000 auto-fit draws of the 320x240 frame
  for (int i = 0; i < 1000; i++) lcd.drawJpg(JPG_320_240, JPG_320_240_LEN, VX, VY, VW, VH, 0, 0, 0, 0, datum_t::middle_center);
  heapLine("after +1000 draws");
  Serial.println("PASS if full tick <= 100 ms and largest block does not shrink. Done.");
}
void loop() {}
