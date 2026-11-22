/**************************************************************************
   Прибор «загрузка CPU»: значение приходит с ПК по USB-Serial.

   Протокол: одна строка на значение, например "cpu=42.3\n"
   (годится и просто "42.3\n"). Как посчитать нагрузку — забота
   host/monitor.py; скетч ничего не знает про ОС и про то, откуда число.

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
#define RX_LINE_MAX     24    // максимум символов в одной строке

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
Gauge gauge(display);

float load = 0.0f;              // сглаженное значение — его рисуем
float target = 0.0f;            // последнее полученное с ПК
unsigned long lastRx = 0;       // millis() последней корректной строки
bool linkOk = false;

char rxLine[RX_LINE_MAX];
uint8_t rxLen = 0;
bool rxOverflow = false;

void handleLine(char* s) {
  // Поддерживаем "cpu=42.3" и просто "42.3".
  char* eq = strchr(s, '=');
  const char* num = (eq != nullptr) ? eq + 1 : s;

  char* end = nullptr;
  float v = strtod(num, &end);
  if (end == num) return;  // не число — игнорируем строку

  if (v < 0.0f) v = 0.0f;
  if (v > 100.0f) v = 100.0f;

  target = v;
  lastRx = millis();
  linkOk = true;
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
  gauge.setLabel("CPU", 2);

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
