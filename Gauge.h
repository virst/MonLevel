/**************************************************************************
   Gauge.h — универсальный стрелочный измерительный прибор
   для дисплеев на Adafruit_GFX (SSD1306 128x64 и других).

   Что умеет:
     • дуга шкалы с настраиваемыми начальным и конечным углами;
     • равномерная шкала (setLinearScale) или своя (setMarks) —
       с любыми подписями и неравномерным расположением рисок;
     • красная зона (setRedZone);
     • подпись в центре (setLabel), например "VU";
     • текущее значение (setValue) и стрелка.

   Система координат — как в Adafruit_GFX: (0,0) слева сверху, Y вниз.
   Углы — в градусах: 0° смотрит вправо, 90° — вверх,
   отсчёт против часовой стрелки.

   Компонент рисует в буфер дисплея; вывод на экран делает скетч:
       gauge.draw();
       display.display();
 **************************************************************************/
#ifndef GAUGE_H
#define GAUGE_H

#include <Adafruit_GFX.h>
#include <math.h>
#include <string.h>

class Gauge {
 public:
  // 8, а не 16: каждый Mark — 10 Б SRAM на AVR, а шкалам проекта хватает 7.
  static const uint8_t MAX_MARKS = 8;

  // Одна риска шкалы.
  struct Mark {
    float value;       // значение
    float pos;         // положение на дуге: 0.0 — начало, 1.0 — конец
    const char* text;  // подпись; nullptr — напечатать само значение
  };

  explicit Gauge(Adafruit_GFX& gfx)
      : _gfx(gfx),
        _cx(64), _cy(64), _radius(50),
        _startAngle(150), _endAngle(30),
        _minValue(0), _maxValue(100), _decimals(0),
        _markCount(0), _minorPerGap(0),
        _hasRed(false), _redFrom(0), _redTo(0),
        _label(nullptr), _labelSize(2),
        _value(0) {}

  // ---- настройка ---------------------------------------------------------

  // Центр вращения стрелки, радиус дуги и углы её начала/конца.
  void setGeometry(int16_t cx, int16_t cy, uint8_t radius,
                   float startAngle, float endAngle) {
    _cx = cx;
    _cy = cy;
    _radius = radius;
    _startAngle = startAngle;
    _endAngle = endAngle;
  }

  // Равномерная шкала: риски от minValue до maxValue с шагом step.
  // decimals — сколько знаков после запятой печатать в подписях.
  void setLinearScale(float minValue, float maxValue, float step,
                      uint8_t decimals = 0) {
    _minValue = minValue;
    _maxValue = maxValue;
    _decimals = decimals;
    _markCount = 0;
    if (maxValue <= minValue) return;

    if (step <= 0) {  // только начало и конец
      addMark(minValue, 0.0f, nullptr);
      addMark(maxValue, 1.0f, nullptr);
      return;
    }

    float range = maxValue - minValue;
    for (float v = minValue; v < maxValue && _markCount < MAX_MARKS - 1;
         v += step) {
      addMark(v, (v - minValue) / range, nullptr);
    }
    addMark(maxValue, 1.0f, nullptr);  // конец шкалы — всегда последняя риска
  }

  // Произвольная шкала (например, как у VU-метра).
  // Значения в marks должны идти по возрастанию.
  void setMarks(const Mark* marks, uint8_t count) {
    if (count > MAX_MARKS) count = MAX_MARKS;
    for (uint8_t i = 0; i < count; i++) _marks[i] = marks[i];
    _markCount = count;
    if (count > 0) {
      _minValue = _marks[0].value;
      _maxValue = _marks[count - 1].value;
    }
  }

  // Сколько мелких рисок рисовать между соседними подписанными (0 — нет).
  void setMinorTicks(uint8_t perGap) { _minorPerGap = perGap; }

  // Красная зона от значения from до значения to.
  void setRedZone(float from, float to) {
    _hasRed = true;
    _redFrom = (from < to) ? from : to;
    _redTo = (from < to) ? to : from;
  }

  void clearRedZone() { _hasRed = false; }

  // Подпись в центре прибора (например, "VU" или "V").
  void setLabel(const char* text, uint8_t size = 2) {
    _label = text;
    _labelSize = size;
  }

  void setValue(float value) { _value = value; }
  float value() const { return _value; }

  // ---- отрисовка ---------------------------------------------------------

  void draw(bool clearScreen = true) {
    if (clearScreen) _gfx.fillScreen(BLACK);

    drawArc(_startAngle, _endAngle, _radius);

    if (_hasRed) {
      fillArc(angleOf(positionOf(_redFrom)), angleOf(positionOf(_redTo)),
              _radius - 1.5f, _radius + 1.5f);
    }

    drawTicks();
    drawLabels();
    drawCenterLabel();
    drawNeedle();
  }

 private:
  Adafruit_GFX& _gfx;

  int16_t _cx, _cy;      // центр вращения стрелки
  uint8_t _radius;       // радиус дуги шкалы
  float _startAngle;     // угол начала шкалы
  float _endAngle;       // угол конца шкалы

  float _minValue, _maxValue;
  uint8_t _decimals;
  Mark _marks[MAX_MARKS];
  uint8_t _markCount;
  uint8_t _minorPerGap;

  bool _hasRed;
  float _redFrom, _redTo;

  const char* _label;
  uint8_t _labelSize;

  float _value;

  void addMark(float value, float pos, const char* text) {
    if (_markCount >= MAX_MARKS) return;
    _marks[_markCount].value = value;
    _marks[_markCount].pos = pos;
    _marks[_markCount].text = text;
    _markCount++;
  }

  // Положение значения на дуге (0..1). Для произвольной шкалы
  // интерполируется между соседними рисками.
  float positionOf(float v) const {
    if (_markCount == 0) {
      if (_maxValue <= _minValue) return 0.0f;
      float p = (v - _minValue) / (_maxValue - _minValue);
      return p < 0 ? 0.0f : (p > 1 ? 1.0f : p);
    }
    if (v <= _marks[0].value) return _marks[0].pos;

    for (uint8_t i = 0; i + 1 < _markCount; i++) {
      float v0 = _marks[i].value;
      float v1 = _marks[i + 1].value;
      if (v <= v1) {
        if (v1 <= v0) return _marks[i + 1].pos;
        float t = (v - v0) / (v1 - v0);
        return _marks[i].pos + t * (_marks[i + 1].pos - _marks[i].pos);
      }
    }
    return _marks[_markCount - 1].pos;
  }

  // Угол по положению на дуге.
  float angleOf(float pos) const {
    return _startAngle + pos * (_endAngle - _startAngle);
  }

  // Перевод полярных координат в экранные.
  void polar(float deg, float r, int16_t& x, int16_t& y) const {
    float a = deg * DEG_TO_RAD;
    x = (int16_t)lroundf(_cx + r * cosf(a));
    y = (int16_t)lroundf(_cy - r * sinf(a));
  }

  void drawArc(float a0, float a1, float r) {
    if (a0 == a1) return;
    float step = (a1 > a0) ? 1.0f : -1.0f;
    int16_t x0, y0, x1, y1;
    polar(a0, r, x0, y0);
    for (float a = a0; step > 0 ? a < a1 : a > a1; a += step) {
      float b = a + step;
      if ((step > 0 && b > a1) || (step < 0 && b < a1)) b = a1;
      polar(b, r, x1, y1);
      _gfx.drawLine(x0, y0, x1, y1, WHITE);
      x0 = x1;
      y0 = y1;
    }
  }

  // Залитый участок дуги между радиусами rIn и rOut.
  void fillArc(float a0, float a1, float rIn, float rOut) {
    if (a0 == a1) return;
    float step = (a1 > a0) ? 0.5f : -0.5f;
    for (float a = a0; step > 0 ? a <= a1 : a >= a1; a += step) {
      int16_t xi, yi, xo, yo;
      polar(a, rIn, xi, yi);
      polar(a, rOut, xo, yo);
      _gfx.drawLine(xi, yi, xo, yo, WHITE);
    }
  }

  void drawTick(float angle, uint8_t length) {
    int16_t x0, y0, x1, y1;
    polar(angle, _radius - 1, x0, y0);
    polar(angle, _radius - 1 - length, x1, y1);
    _gfx.drawLine(x0, y0, x1, y1, WHITE);
  }

  void drawTicks() {
    for (uint8_t i = 0; i < _markCount; i++) {
      drawTick(angleOf(_marks[i].pos), 8);
      if (_minorPerGap == 0 || i + 1 >= _markCount) continue;
      for (uint8_t k = 1; k <= _minorPerGap; k++) {
        float t = (float)k / (_minorPerGap + 1);
        float p = _marks[i].pos + t * (_marks[i + 1].pos - _marks[i].pos);
        drawTick(angleOf(p), 4);
      }
    }
  }

  void drawLabels() {
    char buf[16];
    _gfx.setTextSize(1);
    _gfx.setTextColor(WHITE);
    for (uint8_t i = 0; i < _markCount; i++) {
      const char* txt = _marks[i].text;
      if (txt == nullptr) {
        dtostrf(_marks[i].value, 0, _decimals, buf);
        txt = buf;
      }
      int16_t x, y;
      polar(angleOf(_marks[i].pos), _radius + 8, x, y);
      _gfx.setCursor(x - (int16_t)strlen(txt) * 3, y - 4);
      _gfx.print(txt);
    }
  }

  void drawCenterLabel() {
    if (_label == nullptr) return;
    int16_t w = (int16_t)strlen(_label) * 6 * _labelSize;
    int16_t h = 8 * _labelSize;
    _gfx.setTextSize(_labelSize);
    _gfx.setTextColor(WHITE);
    _gfx.setCursor(_cx - w / 2, _cy - 18 - h / 2);
    _gfx.print(_label);
  }

  void drawNeedle() {
    float a = angleOf(positionOf(_value)) * DEG_TO_RAD;
    float ca = cosf(a);
    float sa = sinf(a);
    float len = _radius - 1;

    int16_t tipX = _cx + (int16_t)lroundf(len * ca);
    int16_t tipY = _cy - (int16_t)lroundf(len * sa);
    int16_t bx = (int16_t)lroundf(1.5f * sa);
    int16_t by = (int16_t)lroundf(1.5f * ca);

    _gfx.fillTriangle(_cx - bx, _cy - by, _cx + bx, _cy + by, tipX, tipY,
                      WHITE);
    _gfx.fillCircle(_cx, _cy, 3, WHITE);
  }
};

#endif  // GAUGE_H
