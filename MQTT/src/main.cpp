#include <Arduino.h>
#include <WiFi.h>
#include <time.h>
#include <DHT.h>
#include <TinyGPS++.h>
#include <ArduinoJson.h>
#include <MQTT.h> 

// ================= PENGATURAN PIN =================
#define DHT_PIN     15
#define DHT_TYPE    DHT11
#define MQ2_PIN     34
#define FLAME_PIN   35
#define BUZZER_PIN  18
#define RXD2        16
#define TXD2        17

// ================= PENGATURAN JARINGAN & SERVER =================
const char* ssid = "NamaWiFi";         
const char* password = "password"; 
const char* ntpServer = "sumber sikronisasi waktu";
const long  gmtOffset_sec = 28800; // GMT+8 (WITA / Makassar)
const int   daylightOffset_sec = 0;
const char* serverIP = "ip server"; 

// ================= VARIABEL GLOBAL =================
unsigned long lastSendTime = 0;
const unsigned long INTERVAL_KIRIM = 2000; 
int ackCounter = 0;
int sentCounter = 0;
unsigned long lastCpuTime = 0; // Menampung eksekusi CPU dari siklus sebelumnya
int sequenceNumber = 1;

// ================= INISIALISASI OBJEK =================
DHT dht(DHT_PIN, DHT_TYPE);
TinyGPSPlus gps;
HardwareSerial gpsSerial(2); // Standarisasi menggunakan HardwareSerial seperti CoAP
WiFiClient espClient;
MQTTClient mqttClient(1024); 

// ================= FUNGSI FUZZY LOGIC (MAMDANI) =================
float fuzzifyTurun(float x, float a, float b) {
    if (x <= a) return 1.0;
    if (x >= b) return 0.0;
    return (b - x) / (b - a);
}

float fuzzifySegitiga(float x, float a, float b, float c) {
    if (x <= a || x >= c) return 0.0;
    if (x == b) return 1.0;
    if (x > a && x < b) return (x - a) / (b - a);
    if (x > b && x < c) return (c - x) / (c - b);
    return 0.0;
}

float fuzzifyNaik(float x, float a, float b) {
    if (x <= a) return 0.0;
    if (x >= b) return 1.0;
    return (x - a) / (b - a);
}

float mfOutputAman(float x)     { return fuzzifyTurun(x, 30, 50); }    
float mfOutputWaspada(float x)  { return fuzzifySegitiga(x, 30, 50, 70); } 
float mfOutputBahaya(float x)   { return fuzzifyNaik(x, 50, 80); }     

float hitungCentroidMamdani(float alphaAman, float alphaWaspada, float alphaBahaya) {
    float numerator = 0.0;
    float denominator = 0.0;
    
    for (int x = 0; x <= 100; x++) {
        float muAman = min(alphaAman, mfOutputAman(x));
        float muWaspada = min(alphaWaspada, mfOutputWaspada(x));
        float muBahaya = min(alphaBahaya, mfOutputBahaya(x));
        
        float muAgg = max(muAman, max(muWaspada, muBahaya));
        
        numerator += x * muAgg;
        denominator += muAgg;
    }
    
    if (denominator == 0) return 0.0; 
    return numerator / denominator;
}

String hitungFuzzyMamdani(float suhu, int asap, int api, float &nilaiRisikoKeluar) {
    // 1. FUZZIFIKASI (Pemetaan Masukan / Input)
    // Penamaan variabel di kode vs Skripsi: Rendah=Normal, Normal=Hangat, Tinggi=Panas
    float suhuRendah   = fuzzifyTurun(suhu, 20, 30);
    float suhuNormal   = fuzzifySegitiga(suhu, 25, 30, 35);
    float suhuTinggi   = fuzzifyNaik(suhu, 35, 45); 
    
    // Penamaan variabel di kode vs Skripsi: Sedikit=Tipis, Sedang=Sedang, Banyak=Pekat
    float asapSedikit  = fuzzifyTurun(asap, 500, 1000);
    float asapSedang   = fuzzifySegitiga(asap, 800, 1500, 2000);
    float asapBanyak   = fuzzifyNaik(asap, 1800, 3000); 
    
    // Penamaan variabel di kode vs Skripsi: Dekat=Terang, Sedang=Sedang, Jauh=Redup
    // (KY-026 analog: nilai kecil = api besar/dekat)
    float apiDekat     = fuzzifyTurun(api, 500, 2000); 
    float apiSedang    = fuzzifySegitiga(api, 1500, 2500, 3500);
    float apiJauh      = fuzzifyNaik(api, 3000, 4000);

    float alphaAman = 0.0, alphaWaspada = 0.0, alphaBahaya = 0.0;

    // =================================================================
    // 2. EVALUASI 18 ATURAN FUZZY (Sesuai Tabel 12 Naskah Skripsi)
    // min() melambangkan operator logika AND
    // max() digunakan untuk agregasi / menggabungkan aturan
    // =================================================================
    
    // --- KELOMPOK ATURAN: AMAN ---
    // R1: Normal(Rendah), Tipis(Sedikit), Redup(Jauh)
    alphaAman = max(alphaAman, min(suhuRendah, min(asapSedikit, apiJauh)));
    // R2: Normal(Rendah), Tipis(Sedikit), Sedang
    alphaAman = max(alphaAman, min(suhuRendah, min(asapSedikit, apiSedang)));
    // R3: Normal(Rendah), Sedang, Redup(Jauh)
    alphaAman = max(alphaAman, min(suhuRendah, min(asapSedang, apiJauh)));
    // R7: Hangat(Normal), Tipis(Sedikit), Redup(Jauh)
    alphaAman = max(alphaAman, min(suhuNormal, min(asapSedikit, apiJauh)));

    // --- KELOMPOK ATURAN: WASPADA ---
    // R4: Normal(Rendah), Sedang, Sedang
    alphaWaspada = max(alphaWaspada, min(suhuRendah, min(asapSedang, apiSedang)));
    // R5: Normal(Rendah), Pekat(Banyak), Redup(Jauh)
    alphaWaspada = max(alphaWaspada, min(suhuRendah, min(asapBanyak, apiJauh)));
    // R6: Normal(Rendah), Pekat(Banyak), Sedang
    alphaWaspada = max(alphaWaspada, min(suhuRendah, min(asapBanyak, apiSedang)));
    // R8: Hangat(Normal), Tipis(Sedikit), Sedang
    alphaWaspada = max(alphaWaspada, min(suhuNormal, min(asapSedikit, apiSedang)));
    // R9: Hangat(Normal), Sedang, Redup(Jauh)
    alphaWaspada = max(alphaWaspada, min(suhuNormal, min(asapSedang, apiJauh)));
    // R10: Hangat(Normal), Sedang, Sedang
    alphaWaspada = max(alphaWaspada, min(suhuNormal, min(asapSedang, apiSedang)));
    // R13: Panas(Tinggi), Tipis(Sedikit), Sedang
    alphaWaspada = max(alphaWaspada, min(suhuTinggi, min(asapSedikit, apiSedang)));

    // --- KELOMPOK ATURAN: BAHAYA ---
    // R11: Hangat(Normal), Pekat(Banyak), Sedang
    alphaBahaya = max(alphaBahaya, min(suhuNormal, min(asapBanyak, apiSedang)));
    // R12: Hangat(Normal), Pekat(Banyak), Terang(Dekat)
    alphaBahaya = max(alphaBahaya, min(suhuNormal, min(asapBanyak, apiDekat)));
    // R14: Panas(Tinggi), Tipis(Sedikit), Terang(Dekat)
    alphaBahaya = max(alphaBahaya, min(suhuTinggi, min(asapSedikit, apiDekat)));
    // R15: Panas(Tinggi), Sedang, Sedang
    alphaBahaya = max(alphaBahaya, min(suhuTinggi, min(asapSedang, apiSedang)));
    // R16: Panas(Tinggi), Sedang, Terang(Dekat)
    alphaBahaya = max(alphaBahaya, min(suhuTinggi, min(asapSedang, apiDekat)));
    // R17: Panas(Tinggi), Pekat(Banyak), Sedang
    alphaBahaya = max(alphaBahaya, min(suhuTinggi, min(asapBanyak, apiSedang)));
    // R18: Panas(Tinggi), Pekat(Banyak), Terang(Dekat)
    alphaBahaya = max(alphaBahaya, min(suhuTinggi, min(asapBanyak, apiDekat)));

    // Fallback System (Keamanan)
    // Jika ada error pembacaan sensor yang berada di luar 18 logika di atas, kembalikan ke status AMAN
    if (alphaAman == 0 && alphaWaspada == 0 && alphaBahaya == 0) {
        alphaAman = 1.0; 
    }

    // 3. DEFUZZIFIKASI (Center of Gravity / Centroid)
    nilaiRisikoKeluar = hitungCentroidMamdani(alphaAman, alphaWaspada, alphaBahaya);

    // 4. PENENTUAN STATUS & AKTUATOR BUZZER
    if (nilaiRisikoKeluar >= 65) {
        digitalWrite(BUZZER_PIN, HIGH);
        return "Bahaya";
    } else if (nilaiRisikoKeluar >= 35) { // Disesuaikan dengan batas Waspada di Skripsi
        digitalWrite(BUZZER_PIN, LOW);
        return "Waspada";
    } else {
        digitalWrite(BUZZER_PIN, LOW);
        return "Aman";
    }
}

// ================= SETUP =================
void setup() {
    Serial.begin(115200);
    gpsSerial.begin(9600, SERIAL_8N1, RXD2, TXD2);
    
    pinMode(MQ2_PIN, INPUT);
    pinMode(FLAME_PIN, INPUT);
    pinMode(BUZZER_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, LOW);
    analogReadResolution(12);
    dht.begin();

    Serial.print("Menghubungkan WiFi");
    WiFi.begin(ssid, password);
    while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
    Serial.println("\n[BERHASIL] WiFi Terhubung.");
    Serial.print("IP ESP32: ");
    Serial.println(WiFi.localIP());

    // ==============================================================
    // BLOK PENGUNCI SINKRONISASI WAKTU (WAJIB UNTUK PENGUJIAN QoS)
    // ==============================================================
    Serial.print("Menunggu sinkronisasi waktu NTP (Internet)");
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    
    time_t now = time(nullptr);
    // Program akan diblokir di sini sampai detik Unix melewati tahun 2001 (1 miliar)
    while (now < 1000000000) {
        delay(500);
        Serial.print(".");
        now = time(nullptr);
    }
    Serial.println("\n[BERHASIL] Waktu universal telah tersinkronisasi!");
    // ==============================================================
    
    mqttClient.begin(serverIP, 1883, espClient);
}

// ================= LOOP =================
void loop() {
    mqttClient.loop();
    delay(10); 

    if (!mqttClient.connected()) reconnectMQTT();

    // 1. BACA GPS SECARA REAL-TIME (Mencegah Buffer Overflow)
    while (gpsSerial.available() > 0) {
        gps.encode(gpsSerial.read());
    }
    
    unsigned long currentMillis = millis();
    
    if (currentMillis - lastSendTime >= INTERVAL_KIRIM) {
        lastSendTime = currentMillis;
        
        // 2. MULAI UKUR TOTAL WAKTU (KOMPUTASI + TRANSMISI MQTT)
        unsigned long startTime = micros();
        
        struct timeval tv;
        gettimeofday(&tv, NULL);
        long long currentTimestamp = (long long)tv.tv_sec * 1000L + (long long)tv.tv_usec / 1000L;
        
        float suhu = dht.readTemperature();
        if (isnan(suhu)) suhu = 0;
        int asapADC = analogRead(MQ2_PIN);
        int apiADC = analogRead(FLAME_PIN);
        
        // 3. AMBIL DATA KOORDINAT YANG SUDAH JADI
        float latitude = gps.location.isValid() ? gps.location.lat() : 0.0;
        float longitude = gps.location.isValid() ? gps.location.lng() : 0.0;
        
        float persentaseRisiko = 0;
        String statusFuzzy = hitungFuzzyMamdani(suhu, asapADC, apiADC, persentaseRisiko);

        JsonDocument doc;
        doc["seq"] = sequenceNumber;
        doc["timestamp"] = currentTimestamp;
        doc["suhu"] = suhu;
        doc["asap"] = asapADC;
        doc["api"] = apiADC;
        doc["lat"] = latitude;
        doc["lng"] = longitude;
        doc["risiko"] = persentaseRisiko;
        doc["status"] = statusFuzzy;
        doc["cpuTime"] = lastCpuTime; // Kirim rekam waktu dari siklus sebelumnya
        
        String payloadJSON;
        serializeJson(doc, payloadJSON);
        
        // Eksekusi QoS 1 Blocking
        bool publishSuccess = mqttClient.publish("sensor/kebakaran", payloadJSON.c_str(), false, 1); 
        
        // 4. HENTIKAN PEWAKTUAN SETELAH PUBACK DITERIMA
        unsigned long endTime = micros();
        lastCpuTime = endTime - startTime; // Simpan untuk dikirim di siklus berikutnya
        
        sentCounter++;
        
        Serial.println("\n==================================================");
        if (publishSuccess) {
            ackCounter++;
            Serial.printf("[PACKET %d] MQTT QoS 1 -> DELIVERED (PUBACK OK)\n", sequenceNumber);
        } else {
            Serial.printf("[PACKET %d] ❌ MQTT QoS 1 -> FAILED/TIMEOUT\n", sequenceNumber);
        }
        Serial.printf("CPU + Network Time : %lu us\n", lastCpuTime); // Tampilkan real-time di Serial Monitor
        Serial.printf("Sensor  : Suhu = %.1f C | Asap = %d ADC | Api = %d ADC\n", suhu, asapADC, apiADC);
        Serial.printf("Fuzzy   : Risiko = %.1f%% | Status = %s\n", persentaseRisiko, statusFuzzy.c_str());
        Serial.printf("Lokasi  : Lat = %.6f | Lng = %.6f\n", latitude, longitude);
        Serial.printf("Tracker : Sent = %d | PUBACK = %d\n", sentCounter, ackCounter);
        Serial.println("==================================================");
        
        sequenceNumber++;
    }
}
