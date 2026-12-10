#include <EEPROM.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// Arduino Uno: датчики через CD74HC4067, светодиоды через 74HC595.
const byte S0 = 2, S1 = 3, S2 = 4, S3 = 5;
const byte SENSOR = A0;
const byte BTN_MODE = 6, BTN_REC = 7, BTN_LOAD = 11;
const byte LED_DATA = 8, LED_CLOCK = 9, LED_LATCH = 10;
const byte BUZZER = 13;

// ✅ Ноты по порядку слева направо (До, Ре, Ми, Фа, Соль, Ля, Си)
const byte channels[7] = {6, 5, 1, 0, 2, 3, 4};
const unsigned int notes[7] = {262, 294, 330, 349, 392, 440, 494};
const char* noteNames[7] = {"Do", "Re", "Mi", "Fa", "Sol", "La", "Si"};

int baseline[7];
// ✅ Индивидуальные пороги против шумов
const int threshold[7] = {40, 30, 25, 25, 20, 20, 15};
bool active[7] = {false, false, false, false, false, false, false};

const byte MODE_FREE = 0, MODE_LEARN = 1;
byte mode = MODE_FREE;
bool recording = false, playing = false;
byte learningIndex = 0;
bool learningWaitRelease = false;
int sounding = -1;

const byte MAX_EVENTS = 80;
int8_t eventNote[MAX_EVENTS];
uint16_t eventTick[MAX_EVENTS];
byte eventCount = 0;
uint16_t totalTicks = 0;
unsigned long recordStart = 0, playStart = 0;
byte playIndex = 0;
int lastRecorded = -2;
bool hasRecording = false;

// Для коротких/длинных нажатий
unsigned long btn1PressTime = 0;
unsigned long btn2PressTime = 0;
bool btn1Pressed = false;
bool btn2Pressed = false;

// 🎵 МЕЛОДИЯ "В лесу родилась ёлочка"
// 0=До, 1=Ре, 2=Ми, 3=Фа, 4=Соль, 5=Ля, 6=Си
const byte melody[] = {
  2, 2, 2, 
  2, 2, 2, 
  2, 4, 0, 1, 2, 
  3, 3, 3, 3, 
  3, 2, 2, 2, 2, 
  1, 1, 2, 1, 4
};
const byte melodyLength = 25;

// ДИСПЛЕЙ
LiquidCrystal_I2C lcd(0x27, 16, 2);
byte lastShownMode = 255;
int lastShownNote = -2;
byte lastShownLearn = 255;

void setLEDs(byte mask) {
  digitalWrite(LED_LATCH, LOW);
  shiftOut(LED_DATA, LED_CLOCK, MSBFIRST, mask);
  digitalWrite(LED_LATCH, HIGH);
}

void allLEDsOff() { setLEDs(255); }

// ✅ Диод загорается над струной, которую нужно сыграть по мелодии
void showLearningLED() {
  byte targetString = melody[learningIndex];
  byte mask = 255;
  // targetString=0 (До, левая) → Q7 (левый диод), targetString=6 (Си, правая) → Q1 (правый)
  bitClear(mask, 7 - targetString);
  setLEDs(mask);
}

void blinkConfirm(byte times) {
  for (byte i = 0; i < times; i++) {
    setLEDs(0);
    delay(80);
    allLEDsOff();
    delay(100);
  }
  if (mode == MODE_LEARN) showLearningLED();
}

// ==========================================
// ОБНОВЛЕНИЕ ДИСПЛЕЯ
// ==========================================
void updateDisplay() {
  byte currentMode;
  if (playing) currentMode = 3;
  else if (recording) currentMode = 2;
  else if (mode == MODE_LEARN) currentMode = 1;
  else currentMode = 0;

  if (currentMode != lastShownMode) {
    lastShownMode = currentMode;
    lcd.setCursor(0, 0);
    switch (currentMode) {
      case 0: lcd.print("MODE: FREE PLAY "); break;
      case 1: lcd.print("MODE: LEARNING  "); break;
      case 2: lcd.print("MODE: RECORDING "); break;
      case 3: lcd.print("MODE: PLAYBACK  "); break;
    }
  }

  if (currentMode == 1) {
    byte targetString = melody[learningIndex];
    if (targetString != lastShownLearn) {
      lastShownLearn = targetString;
      lcd.setCursor(0, 1);
      lcd.print("Play: ");
      lcd.print(noteNames[targetString]);
      lcd.print("          ");
    }
  } else if (currentMode == 2) {
    if (sounding != lastShownNote) {
      lastShownNote = sounding;
      lcd.setCursor(0, 1);
      if (sounding >= 0) {
        lcd.print("Rec: ");
        lcd.print(noteNames[sounding]);
        lcd.print("          ");
      } else {
        lcd.print("Recording...    ");
      }
    }
  } else if (currentMode == 3) {
    if (sounding != lastShownNote) {
      lastShownNote = sounding;
      lcd.setCursor(0, 1);
      if (sounding >= 0) {
        lcd.print("Play: ");
        lcd.print(noteNames[sounding]);
        lcd.print("          ");
      } else {
        lcd.print("Playing...      ");
      }
    }
  } else {
    if (sounding != lastShownNote) {
      lastShownNote = sounding;
      lcd.setCursor(0, 1);
      if (sounding >= 0) {
        lcd.print("Note: ");
        lcd.print(noteNames[sounding]);
        lcd.print("          ");
      } else {
        lcd.print("Ready           ");
      }
    }
  }
}

int readSensor(byte i) {
  byte ch = channels[i];
  digitalWrite(S0, bitRead(ch, 0));
  digitalWrite(S1, bitRead(ch, 1));
  digitalWrite(S2, bitRead(ch, 2));
  digitalWrite(S3, bitRead(ch, 3));
  delayMicroseconds(400);
  analogRead(SENSOR);
  return analogRead(SENSOR);
}

void calibrate() {
  Serial.println(F("CALIBRATION: do not block lasers"));
  delay(1800);
  for (byte i = 0; i < 7; i++) {
    long sum = 0;
    for (byte j = 0; j < 15; j++) sum += readSensor(i);
    baseline[i] = sum / 15;
    Serial.print(F("J")); Serial.print(i + 1);
    Serial.print(F(" base=")); Serial.println(baseline[i]);
  }
}

int scanStrings() {
  int first = -1;
  for (byte i = 0; i < 7; i++) {
    int value = readSensor(i);
    active[i] = (value > baseline[i] + threshold[i]);
    if (active[i] && first == -1) first = i;
  }
  return first;
}

void playNote(int index) {
  if (index == sounding) return;
  sounding = index;
  if (index < 0) noTone(BUZZER);
  else tone(BUZZER, notes[index]);
}

uint16_t elapsedTicks(unsigned long start) {
  unsigned long t = (millis() - start) / 20UL;
  if (t > 65535UL) t = 65535UL;
  return (uint16_t)t;
}

void appendEvent(int note, uint16_t tick) {
  if (eventCount >= MAX_EVENTS) return;
  eventNote[eventCount] = note;
  eventTick[eventCount] = tick;
  eventCount++;
}

void stopRecording() {
  if (!recording) return;
  totalTicks = elapsedTicks(recordStart);
  recording = false;
  hasRecording = eventCount > 0;
  Serial.print(F("RECORD STOP; events=")); Serial.println(eventCount);
  blinkConfirm(2);
}

void stopPlayback() {
  if (!playing) return;
  playing = false;
  playNote(-1);
  Serial.println(F("PLAY STOP"));
  if (mode == MODE_LEARN) showLearningLED();
  else allLEDsOff();
}

void startRecording() {
  stopPlayback();
  mode = MODE_FREE;
  allLEDsOff();
  eventCount = 0;
  totalTicks = 0;
  hasRecording = false;
  lastRecorded = -2;
  recording = true;
  recordStart = millis();
  Serial.println(F("RECORD START"));
  blinkConfirm(1);
}

void startPlayback() {
  if (recording) stopRecording();
  if (!hasRecording || eventCount == 0) {
    Serial.println(F("NO RECORDING"));
    blinkConfirm(3);
    lcd.setCursor(0, 1);
    lcd.print("NO RECORDING      ");
    return;
  }
  mode = MODE_FREE;
  allLEDsOff();
  playNote(-1);
  playing = true;
  playIndex = 0;
  playStart = millis();
  Serial.println(F("PLAY START"));
}

void updatePlayback() {
  uint16_t nowTick = elapsedTicks(playStart);
  while (playIndex < eventCount && nowTick >= eventTick[playIndex]) {
    playNote(eventNote[playIndex]);
    playIndex++;
  }
  if (nowTick >= totalTicks) stopPlayback();
}

void saveRecording() {
  if (recording) stopRecording();
  if (!hasRecording || eventCount == 0) {
    Serial.println(F("SAVE: NOTHING TO SAVE"));
    blinkConfirm(3);
    lcd.setCursor(0, 1);
    lcd.print("NOTHING TO SAVE   ");
    return;
  }
  EEPROM.update(0, 0);
  EEPROM.update(2, eventCount);
  EEPROM.put(3, totalTicks);
  int address = 5;
  for (byte i = 0; i < eventCount; i++) {
    EEPROM.update(address++, (byte)(eventNote[i] + 1));
    EEPROM.put(address, eventTick[i]);
    address += 2;
  }
  EEPROM.update(1, 0x52);
  EEPROM.update(0, 0x4C);
  Serial.println(F("SAVED TO EEPROM"));
  blinkConfirm(2);
  lcd.setCursor(0, 1);
  lcd.print("SAVED!            ");
}

void loadRecording() {
  if (EEPROM.read(0) != 0x4C || EEPROM.read(1) != 0x52) return;
  byte count = EEPROM.read(2);
  if (count == 0 || count > MAX_EVENTS) return;
  uint16_t duration;
  EEPROM.get(3, duration);
  int address = 5;
  uint16_t previousTick = 0;
  for (byte i = 0; i < count; i++) {
    byte n = EEPROM.read(address++);
    uint16_t t;
    EEPROM.get(address, t);
    address += 2;
    if (n > 7 || t < previousTick || t > duration) return;
    eventNote[i] = (int8_t)n - 1;
    eventTick[i] = t;
    previousTick = t;
  }
  eventCount = count;
  totalTicks = duration;
  hasRecording = true;
  Serial.println(F("SAVED MELODY LOADED"));
}

// ✅ ОБРАБОТКА КНОПОК: D6, D7, D11
void checkButtons() {
  // Кнопка 1 (D6) - коричневая
  byte reading1 = digitalRead(BTN_MODE);
  if (reading1 == LOW && !btn1Pressed) {
    btn1PressTime = millis();
    btn1Pressed = true;
  } else if (reading1 == HIGH && btn1Pressed) {
    unsigned long pressDuration = millis() - btn1PressTime;
    btn1Pressed = false;

    if (pressDuration < 1000) {
      // Короткое — MODE (FREE PLAY / LEARNING)
      Serial.println(F("BTN1 SHORT: MODE"));
      if (recording) stopRecording();
      stopPlayback();
      mode = (mode == MODE_FREE) ? MODE_LEARN : MODE_FREE;
      learningIndex = 0;
      learningWaitRelease = false;
      playNote(-1);
      if (mode == MODE_LEARN) {
        showLearningLED();
        Serial.println(F("MODE: LEARNING (Yolochka)"));
      } else {
        allLEDsOff();
        Serial.println(F("MODE: FREE PLAY"));
      }
    } else {
      // Длинное — SAVE
      Serial.println(F("BTN1 LONG: SAVE"));
      saveRecording();
    }
  }

  // Кнопка 2 (D7) - красная
  byte reading2 = digitalRead(BTN_REC);
  if (reading2 == LOW && !btn2Pressed) {
    btn2PressTime = millis();
    btn2Pressed = true;
  } else if (reading2 == HIGH && btn2Pressed) {
    unsigned long pressDuration = millis() - btn2PressTime;
    btn2Pressed = false;

    if (pressDuration < 1000) {
      // Короткое — REC
      Serial.println(F("BTN2 SHORT: REC"));
      if (recording) stopRecording();
      else startRecording();
    } else {
      // Длинное — PLAY
      Serial.println(F("BTN2 LONG: PLAY"));
      if (playing) stopPlayback();
      else startPlayback();
    }
  }

  // Кнопка 3 (D11) - белая, LOAD
  if (digitalRead(BTN_LOAD) == LOW) {
    delay(50); // антидребезг
    if (digitalRead(BTN_LOAD) == LOW) {
      Serial.println(F("BTN3: LOAD"));
      loadRecording();
      if (hasRecording) {
        Serial.println(F("MELODY LOADED FROM EEPROM"));
        lcd.setCursor(0, 1);
        lcd.print("LOADED!           ");
        blinkConfirm(2);
      } else {
        Serial.println(F("NOTHING IN EEPROM"));
        lcd.setCursor(0, 1);
        lcd.print("NOTHING SAVED     ");
        blinkConfirm(3);
      }
      while (digitalRead(BTN_LOAD) == LOW) delay(10); // ждём отпускания
    }
  }
}

// ✅ РЕЖИМ ОБУЧЕНИЯ ПО МЕЛОДИИ "ЁЛОЧКА"
void updateLearning() {
  byte targetString = melody[learningIndex];

  if (learningWaitRelease) {
    bool any = false;
    for (byte i = 0; i < 7; i++) if (active[i]) any = true;
    if (!any) learningWaitRelease = false;
    return;
  }

  if (!active[targetString]) return;

  tone(BUZZER, notes[targetString], 200);
  Serial.print(F("LEARN OK: Step ")); Serial.print(learningIndex);
  Serial.print(F(" Note: ")); Serial.println(noteNames[targetString]);

  learningIndex++;

  if (learningIndex >= melodyLength) {
    learningIndex = 0;
    blinkConfirm(3);
    lcd.setCursor(0, 1);
    lcd.print("DONE! Restart...");
    delay(1000);
  }

  showLearningLED();
  learningWaitRelease = true;
}

void setup() {
  Serial.begin(9600);

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("Laser Harp v1.0 ");
  lcd.setCursor(0, 1);
  lcd.print("Initializing... ");
  delay(1000);

  pinMode(LED_DATA, OUTPUT);
  pinMode(LED_CLOCK, OUTPUT);
  pinMode(LED_LATCH, OUTPUT);
  allLEDsOff();
  pinMode(BUZZER, OUTPUT);
  noTone(BUZZER);
  pinMode(S0, OUTPUT); pinMode(S1, OUTPUT);
  pinMode(S2, OUTPUT); pinMode(S3, OUTPUT);
  pinMode(BTN_MODE, INPUT_PULLUP);
  pinMode(BTN_REC, INPUT_PULLUP);
  pinMode(BTN_LOAD, INPUT_PULLUP);

  calibrate();
  loadRecording();

  Serial.println(F("READY: FREE PLAY"));
  Serial.println(F("BTN1(D6): short=MODE, long=SAVE"));
  Serial.println(F("BTN2(D7): short=REC, long=PLAY"));
  Serial.println(F("BTN3(D11): LOAD from EEPROM"));

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("MODE: FREE PLAY ");
  lcd.setCursor(0, 1);
  lcd.print("Ready           ");
}

void loop() {
  checkButtons();
  if (playing) {
    updatePlayback();
    updateDisplay();
    return;
  }
  int currentNote = scanStrings();
  if (mode == MODE_LEARN && !recording) {
    updateLearning();
    updateDisplay();
    return;
  }
  playNote(currentNote);
  if (recording && currentNote != lastRecorded) {
    appendEvent(currentNote, elapsedTicks(recordStart));
    lastRecorded = currentNote;
    if (eventCount == MAX_EVENTS) {
      Serial.println(F("RECORD BUFFER FULL"));
      stopRecording();
    }
  }
  updateDisplay();
}
