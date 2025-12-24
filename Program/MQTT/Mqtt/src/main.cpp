#include <DHT.h>
#include <TinyGPSPlus.h>
#include <HardwareSerial.h>

// ================= PIN =================
#define MQ2_PIN      34
#define FLAME_PIN   35
#define DHT_PIN      4
#define BUZZER_PIN  25

#define DHTTYPE DHT11

// ================= OBJECT =================
DHT dht(DHT_PIN, DHTTYPE);
TinyGPSPlus gps;
HardwareSerial gpsSerial(2);

// ================= FUZZY FUNCTION =================
float fuzzyLow(float x, float a, float b) {
  if (x <= a) return 1;
  else if (x >= b) return 0;
  else return (b - x) / (b - a);
}

float fuzzyMedium(float x, float a, float b, float c) {
  if (x <= a || x >= c) return 0;
  else if (x == b) return 1;
  else if (x < b) return (x - a) / (b - a);
  else return (c - x) / (c - b);
}

float fuzzyHigh(float x, float a, float b) {
  if (x <= a) return 0;
  else if (x >= b) return 1;
  else return (x - a) / (b - a);
}

// ================= DEFUZZIFICATION =================
float defuzzification(float aman, float waspada, float bahaya) {
  float num = (aman * 30) + (waspada * 60) + (bahaya * 90);
  float den = aman + waspada + bahaya;
  if (den == 0) return 0;
  return num / den;
}

// ================= SETUP =================
void setup() {
  Serial.begin(115200);
  dht.begin();

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  gpsSerial.begin(9600, SERIAL_8N1, 16, 17);

  Serial.println("=== Sistem Deteksi Kebakaran IoT (Fuzzy Mamdani + GPS + Alarm) ===");
}

// ================= LOOP =================
void loop() {

  // ===== SENSOR READ =====
  int asap = analogRead(MQ2_PIN);
  int api  = analogRead(FLAME_PIN);
  float suhu = dht.readTemperature();

  // ===== GPS READ =====
  while (gpsSerial.available()) {
    gps.encode(gpsSerial.read());
  }

  float latitude  = gps.location.isValid() ? gps.location.lat() : 0.0;
  float longitude = gps.location.isValid() ? gps.location.lng() : 0.0;

  // ===== FUZZIFICATION =====
  float asapRendah  = fuzzyLow(asap, 200, 400);
  float asapSedang  = fuzzyMedium(asap, 300, 500, 700);
  float asapTinggi  = fuzzyHigh(asap, 600, 800);

  float suhuNormal  = fuzzyLow(suhu, 25, 35);
  float suhuPanas   = fuzzyMedium(suhu, 30, 40, 50);
  float suhuSangatPanas = fuzzyHigh(suhu, 45, 60);

  float apiTidakAda = fuzzyLow(api, 1000, 3000);
  float apiAda      = fuzzyHigh(api, 2000, 4000);

  // ===== INFERENCE RULE (MAMDANI) =====
  float aman = min(asapRendah, min(suhuNormal, apiTidakAda));

  float waspada = max(
    min(asapSedang, suhuPanas),
    min(asapRendah, apiAda)
  );

  float bahaya = max(
    min(asapTinggi, suhuSangatPanas),
    min(asapTinggi, apiAda)
  );

  // ===== DEFUZZIFICATION =====
  float statusKebakaran = defuzzification(aman, waspada, bahaya);

  // ===== BUZZER CONTROL =====
  if (statusKebakaran < 40) {
    digitalWrite(BUZZER_PIN, LOW);        // AMAN
  }
  else if (statusKebakaran < 70) {
    digitalWrite(BUZZER_PIN, HIGH);       // WASPADA
    delay(200);
    digitalWrite(BUZZER_PIN, LOW);
    delay(200);
  }
  else {
    digitalWrite(BUZZER_PIN, HIGH);       // BAHAYA
  }

  // ===== SERIAL MONITOR =====
  Serial.println("----------------------------------");
  Serial.print("Asap MQ-2      : "); Serial.println(asap);
  Serial.print("Suhu           : "); Serial.print(suhu); Serial.println(" °C");
  Serial.print("Sensor Api     : "); Serial.println(api);
  Serial.print("Latitude       : "); Serial.println(latitude, 6);
  Serial.print("Longitude      : "); Serial.println(longitude, 6);

  Serial.print("Status Sistem  : ");
  if (statusKebakaran < 40) Serial.println("AMAN");
  else if (statusKebakaran < 70) Serial.println("WASPADA");
  else Serial.println("BAHAYA");

  delay(2000);
}