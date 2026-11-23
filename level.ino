/**************************************************************************
   Прибор-монитор ПК: показывает загрузку процессора ИЛИ оперативной памяти.

   Что именно показывать, выбирается при компиляции константой METRIC
   ниже. Одновременный показ двух величин и переключение на ходу
   не поддерживаются: для другой метрики нужно поменять METRIC и
   перепрошить плату.

   Значение приходит с ПК по USB-Serial одной строкой с несколькими полями:
       cpu=42.3 ram=61.2\n
   Прошивка берёт из строки то поле, которое выбрано в METRIC. Как считать
   эти проценты — забота host/monitor.py; скетч ничего не знает про ОС.

   Вся отрисовка — в Gauge.h.
 **************************************************************************/

#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <stdlib.h>
#include <string.h>
#include "Gauge.h"

#define SCREEN_WIDTH   128
#define SCREEN_HEIGHT  64
#define OLED_RESET     -1
#define SCREEN_ADDRESS 0x3C

#define LINK_BAUD       115200
#define LINK_TIMEOUT_MS 2500  // столько ждём данные, прежде чем считать связь потерянной
#define RX_LINE_MAX     32    // максимум символов в одной строке

// ---- Что показываем на приборе ------------------------------------------
#define METRIC_CPU 0
#define METRIC_RAM 1

#define METRIC METRIC_RAM  // METRIC_CPU или METRIC_RAM — и перепрошить

#if METRIC == METRIC_CPU
#define METRIC_KEY   "cpu"
#define METRIC_LABEL "CPU"
#elif METRIC == METRIC_RAM
#define METRIC_KEY   "ram"
#define METRIC_LABEL "RAM"
#else
#error "METRIC must be METRIC_CPU or METRIC_RAM"
#endif

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
Gauge gauge(display);

float load = 0.0f;              // сглаженное значение — его рисуем
float target = 0.0f;            // последнее полученное с ПК
unsigned long lastRx = 0;       // millis() последней корректной строки
bool linkOk = false;

char rxLine[RX_LINE_MAX];
uint8_t rxLen = 0;
bool rxOverflow = false;

// Разбирает строку из полей "ключ=значение", разделённых пробелами,
// запятыми или точками с запятой: "cpu=42.3 ram=61.2".
// Берём только поле выбранной метрики; строку без ключей ("42.3")
// тоже принимаем — как значение выбранной метрики.
void handleLine(char* s) {
  bool gotValue = false;
  char* p = s;

  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == ',' || *p == ';') p++;
    if (*p == '\0') break;

    char* tok = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',' && *p != ';') p++;
    char saved = *p;
    *p = '\0';

    char* eq = strchr(tok, '=');
    const char* num = tok;
    const char* key = nullptr;
    if (eq != nullptr) {
      *eq = '\0';
      key = tok;
      num = eq + 1;
    }

    if (key == nullptr || strcmp(key, METRIC_KEY) == 0) {
      char* end = nullptr;
      float v = strtod(num, &end);
      if (end != num) {  // иначе это не число — поле игнорируем
        if (v < 0.0f) v = 0.0f;
        if (v > 100.0f) v = 100.0f;
        target = v;
        gotValue = true;
      }
    }

    if (saved == '\0') break;
    p++;  // переступили через разделитель, который только что обнулили
  }

  if (gotValue) {
    lastRx = millis();
    linkOk = true;
  }
}

void pollSerial() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();

    if (c == '\n' || c == '\r') {
      if (rxLen > 0 && !rxOverflow) {
        rxLine[rxLen] = '\0';
        handleLine(rxLine);
      }
      rxLen = 0;
      rxOverflow = false;
      continue;
    }

    if (rxLen < RX_LINE_MAX - 1) {
      rxLine[rxLen++] = c;
    } else {
      rxOverflow = true;  // строка слишком длинная — выбросим её целиком
    }
  }
}

void drawLinkDot() {
  // Точка в правом верхнем углу: залитая — данные идут, контур — связи нет.
  if (linkOk) {
    display.fillCircle(SCREEN_WIDTH - 6, 5, 2, WHITE);
  } else {
    display.drawCircle(SCREEN_WIDTH - 6, 5, 2, WHITE);
  }
}

void setup() {
  Serial.begin(LINK_BAUD);
  delay(200);

  if (!display.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS)) {
    Serial.println(F("SSD1306 allocation failed"));
    for (;;);  // дальше работать нет смысла
  }
  Wire.setClock(400000);  // быстрее обновление экрана

  gauge.setGeometry(64, 64, 50, 150, 30);
  gauge.setLinearScale(0, 100, 20);  // 0..100 %, подписи через 20
  gauge.setMinorTicks(3);            // мелкие риски через 5 %
  gauge.setRedZone(80, 100);         // красная зона от 80 %
  gauge.setLabel(METRIC_LABEL, 2);

  display.clearDisplay();
  gauge.draw();
  display.display();
}

void loop() {
  pollSerial();

  // ПК молчит — не держим «залипшую» стрелку.
  if (linkOk && millis() - lastRx > LINK_TIMEOUT_MS) {
    linkOk = false;
    target = 0.0f;
  }

  // Плавный ход: быстрая атака, медленный спад (данные приходят реже, чем рисуем).
  float k = (target > load) ? 0.35f : 0.10f;
  load += (target - load) * k;

  gauge.setValue(load);
  gauge.draw();
  drawLinkDot();
  display.display();

  delay(20);
}
