/**************************************************************************
   Прибор-монитор ПК с двумя экранами на одной шине I2C:

     • 0x3C — загрузка процессора (CPU), шкала 0…100 %;
     • 0x3D — занятая оперативная память (RAM), по умолчанию в гигабайтах
              (шкала подстраивается под объём памяти ПК).

   Адреса заданы константами ADDR_CPU и ADDR_RAM ниже — их можно поменять
   местами, если экраны стоят наоборот.

   Значение приходит с ПК по USB-Serial одной строкой с несколькими полями:
       cpu=42.3 ram=61.2 ram_total=47.9\n
   cpu, ram — проценты; ram_total — объём оперативной памяти в гигабайтах.
   Как считать эти числа — забота host/monitor.py; скетч ничего не знает про ОС.

   Вся отрисовка — в Gauge.h.

   ПАМЯТЬ: у AVR (Uno/Nano) всего 2 КБ SRAM, а один кадр SSD1306 128×64 —
   это 1 КБ. Поэтому здесь используется ОДИН буфер дисплея: сначала в него
   рисуется прибор CPU и отправляется на 0x3C, затем буфер перерисовывается
   под RAM и отправляется на 0x3D. Два отдельных объекта Adafruit_SSD1306
   заняли бы 2 КБ только под буферы и на Uno не поместились бы.

   Стеку тоже нужен запас: если SRAM впритык, на пике вызовов (dtostrf,
   strtod, отрисовка, прерывания TWI) стек залезает в хвост буфера — и в
   правом нижнем углу экрана появляется «живой» мусор, меняющийся от
   кадра к кадру. Поэтому рисок шкалы не больше 8 (Gauge.h), таблица шагов
   в flash, а приёмный буфер строки минимальный.
 **************************************************************************/

#include <Wire.h>
#include <avr/pgmspace.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Gauge.h"

#define SCREEN_WIDTH   128
#define SCREEN_HEIGHT  64
#define OLED_RESET     -1

// Адреса экранов на шине I2C. Поменяйте местами, если нужно.
#define ADDR_CPU 0x3C
#define ADDR_RAM 0x3D

#define LINK_BAUD       115200
#define LINK_TIMEOUT_MS 2500  // столько ждём данные, прежде чем считать связь потерянной
#define RX_LINE_MAX     40    // максимум символов в одной строке (протокол ≤ 35)

// Что показывать на экране RAM: 1 — гигабайты, 0 — проценты.
#define RAM_IN_GB 1

// Пока с ПК не пришёл реальный объём памяти, шкала в гигабайтах такая.
// Дальше она сама подстроится под фактический объём (поле ram_total).
#define RAM_TOTAL_FALLBACK_GB 16.0f


// ---------------------------------------------------------------------------
// Один буфер — два адреса.
//
// Adafruit_SSD1306 хранит адрес в защищённом поле i2caddr, а display()
// отправляет буфер именно на этот адрес. Наследник даёт возможность
// переключить адрес перед отправкой, не заводя второй буфер.
// ---------------------------------------------------------------------------
class MultiSSD1306 : public Adafruit_SSD1306 {
 public:
  MultiSSD1306(uint8_t w, uint8_t h, TwoWire* wire, int8_t rst)
      : Adafruit_SSD1306(w, h, wire, rst) {}

  // Отправить текущее содержимое буфера на экран с адресом addr.
  void showAt(uint8_t addr) {
    i2caddr = (int8_t)addr;
    display();
  }
};

MultiSSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// Один прибор переиспользуется для обоих экранов: перед кадром ему
// настраивается нужная шкала, подпись и значение.
Gauge gauge(display);

// ---- Состояние CPU -------------------------------------------------------
float cpuTarget = 0.0f;  // последнее полученное с ПК
float cpuLoad = 0.0f;    // сглаженное значение — его рисуем

// ---- Состояние RAM -------------------------------------------------------
float ramTarget = 0.0f;      // в единицах экрана RAM (%, либо ГБ)
float ramLoad = 0.0f;        // сглаженное значение
float ramPercent = 0.0f;     // последний процент занятой памяти
float ramTotalGb = RAM_TOTAL_FALLBACK_GB;
float ramScaleMax = 100.0f;  // верх шкалы RAM в текущих единицах

unsigned long lastRx = 0;  // millis() последней корректной строки
bool linkOk = false;

char rxLine[RX_LINE_MAX];
uint8_t rxLen = 0;
bool rxOverflow = false;

// Каждый проход loop рисуем только один экран — так I2C-шина не забивается
// двумя полными кадрами подряд.
bool drawCpuNext = true;

// Шкала 0..100 % с красной зоной от 80 %: для CPU и для RAM в процентах.
void usePercentScale(Gauge& gauge) {
  gauge.setLinearScale(0, 100, 20);
  gauge.setRedZone(80, 100);
}

// Общие настройки геометрии для обоих экранов.
void useCommonGeometry() {
  gauge.setGeometry(64, 64, 50, 150, 30);
  gauge.setMinorTicks(3);  // мелкие риски между подписанными
}

// «Круглый» шаг шкалы, чтобы подписей получалось около шести.
// Таблица в flash (PROGMEM): в SRAM она отъедала бы 28 Б у запаса стека.
float niceStep(float total) {
  static const uint16_t steps[] PROGMEM = {1,   2,   4,   8,   16,  32,  64,
                                           128, 192, 256, 384, 512, 768, 1024};
  float raw = total / 6.0f;
  for (uint8_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
    float s = (float)pgm_read_word(&steps[i]);
    if (s >= raw) return s;
  }
  return (float)pgm_read_word(&steps[sizeof(steps) / sizeof(steps[0]) - 1]);
}

// Шкала 0..(объём RAM) в гигабайтах с подписями по «круглому» шагу.
void useRamGbScale(float totalGb) {
  float step = niceStep(totalGb);
  float maxGb = ceilf(totalGb / step) * step;
  if (maxGb < step) maxGb = step;

  gauge.setLinearScale(0, maxGb, step);
  gauge.setRedZone(maxGb * 0.8f, maxGb);
  ramScaleMax = maxGb;
}

// Пересобрать шкалу RAM под текущий режим/объём и не дать значениям
// оказаться за её пределами.
void refreshRamScale() {
#if RAM_IN_GB
  useRamGbScale(ramTotalGb);
#else
  usePercentScale(gauge);
  ramScaleMax = 100.0f;
#endif
  if (ramTarget > ramScaleMax) ramTarget = ramScaleMax;
  if (ramLoad > ramScaleMax) ramLoad = ramScaleMax;
}

// Проценты занятой памяти -> единицы экрана RAM.
float ramValueFromPercent(float percent) {
#if RAM_IN_GB
  return percent * ramTotalGb / 100.0f;
#else
  return percent;
#endif
}

// Разбирает строку из полей "ключ=значение", разделённых пробелами,
// запятыми или точками с запятой: "cpu=42.3 ram=61.2 ram_total=47.9".
// Строку без ключей ("42.3") считаем процентом CPU.
void handleLine(char* s) {
  bool haveCpu = false;
  float cpuValue = 0.0f;
  bool haveRam = false;
  float ramValue = 0.0f;
  bool haveTotal = false;
  float totalGb = 0.0f;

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

    char* end = nullptr;
    float v = strtod(num, &end);
    if (end != num) {  // иначе это не число — поле игнорируем
      if (v < 0.0f) v = 0.0f;

      if (key == nullptr || strcmp(key, "cpu") == 0) {
        cpuValue = v;
        haveCpu = true;
      } else if (strcmp(key, "ram") == 0) {
        ramValue = v;
        haveRam = true;
      } else if (strcmp(key, "ram_total") == 0) {
        totalGb = v;
        haveTotal = true;
      }
    }

    if (saved == '\0') break;
    p++;  // переступили через разделитель, который только что обнулили
  }

  // Объём памяти мог измениться (другой ПК, апгрейд) — пересобираем шкалу.
  if (haveTotal && fabsf(totalGb - ramTotalGb) > 0.05f) {
    ramTotalGb = totalGb;
    refreshRamScale();
  }

  if (haveCpu) {
    if (cpuValue > 100.0f) cpuValue = 100.0f;
    cpuTarget = cpuValue;
  }

  if (haveRam) {
    if (ramValue > 100.0f) ramValue = 100.0f;
    ramPercent = ramValue;
    ramTarget = ramValueFromPercent(ramPercent);
    if (ramTarget > ramScaleMax) ramTarget = ramScaleMax;
  }

  if (haveCpu || haveRam) {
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

// Настроить общий прибор под кадр CPU.
void configureCpuFrame() {
  useCommonGeometry();
  gauge.setLabel("CPU", 2);
  usePercentScale(gauge);
}

// Настроить общий прибор под кадр RAM.
void configureRamFrame() {
  useCommonGeometry();
  gauge.setLabel("RAM", 2);
#if RAM_IN_GB
  useRamGbScale(ramTotalGb);
#else
  usePercentScale(gauge);
#endif
}

// Нарисовать кадр CPU и отправить его на свой экран.
void drawCpuFrame() {
  configureCpuFrame();
  display.clearDisplay();
  gauge.setValue(cpuLoad);
  gauge.draw(false);
  drawLinkDot();
  display.showAt(ADDR_CPU);
}

// Нарисовать кадр RAM и отправить его на свой экран.
void drawRamFrame() {
  configureRamFrame();
  display.clearDisplay();
  gauge.setValue(ramLoad);
  gauge.draw(false);
  drawLinkDot();
  display.showAt(ADDR_RAM);
}

void setup() {
  Serial.begin(LINK_BAUD);
  delay(200);

  // Первый begin() выделяет буфер (1 КБ) и инициализирует экран 0x3C.
  if (!display.begin(SSD1306_SWITCHCAPVCC, ADDR_CPU)) {
    Serial.println(F("SSD1306 allocation failed"));
    for (;;);  // дальше работать нет смысла
  }
  // Второй экран инициализируем на том же буфере: begin() не выделяет
  // память повторно, а только шлёт команды инициализации на другой адрес.
  if (!display.begin(SSD1306_SWITCHCAPVCC, ADDR_RAM, false, false)) {
    Serial.println(F("SSD1306 init failed (second screen)"));
    for (;;);
  }
  Wire.setClock(400000);  // быстрее обновление экранов

  // Первый кадр — на оба экрана (заодно настраиваются шкалы).
  drawCpuFrame();
  drawRamFrame();
}

void loop() {
  pollSerial();

  // ПК молчит — не держим «залипшие» стрелки.
  if (linkOk && millis() - lastRx > LINK_TIMEOUT_MS) {
    linkOk = false;
    cpuTarget = 0.0f;
    ramTarget = 0.0f;
  }

  // Плавный ход: быстрая атака, медленный спад (данные приходят реже, чем рисуем).
  float kCpu = (cpuTarget > cpuLoad) ? 0.35f : 0.10f;
  cpuLoad += (cpuTarget - cpuLoad) * kCpu;

  float kRam = (ramTarget > ramLoad) ? 0.35f : 0.10f;
  ramLoad += (ramTarget - ramLoad) * kRam;

  // Экраны обновляем по очереди: один полный кадр за проход.
  if (drawCpuNext) {
    drawCpuFrame();
  } else {
    drawRamFrame();
  }
  drawCpuNext = !drawCpuNext;

  delay(5);
}
