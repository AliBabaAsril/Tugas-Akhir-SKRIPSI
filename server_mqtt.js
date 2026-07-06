const express = require('express');
const http = require('http');
const { Server } = require('socket.io');
const fs = require('fs');
const path = require('path');
const createCsvWriter = require('csv-writer').createObjectCsvWriter;
const mqtt = require('mqtt');

// ================= KONFIGURASI (Gunakan ENV jika ada) =================
// Ubah angka 1 di bawah ini menjadi 2, 3, dst saat berganti sesi percobaan
const NOMOR_PERCOBAAN = process.env.PERCOBAAN || 10; 
const PORT_DASHBOARD = process.env.PORT_DASHBOARD || 3000;

const app = express();
app.use(express.static(path.join(__dirname, 'public')));
const server = http.createServer(app);

// Konfigurasi Socket.IO v4
const io = new Server(server, { cors: { origin: "*" } });

// ================= INISIALISASI CSV WRITER =================
const pathFail = path.join(__dirname, `log_mqtt_percobaan${NOMOR_PERCOBAAN}.csv`);
const csvWriter = createCsvWriter({
    path: pathFail,
    header: [
        {id: 'seq', title: 'SEQUENCE'},
        {id: 'timestampESP', title: 'TIMESTAMP_ESP'},
        {id: 'timestampServer', title: 'TIMESTAMP_SERVER'},
        {id: 'suhu', title: 'SUHU'},
        {id: 'asap', title: 'ASAP_ADC'},
        {id: 'api', title: 'API_ADC'},
        {id: 'lat', title: 'LATITUDE'},
        {id: 'lng', title: 'LONGITUDE'},
        {id: 'risiko', title: 'RISIKO_FUZZY'},
        {id: 'status', title: 'STATUS'},
        {id: 'cpuTime', title: 'EXEC_TOTAL_US'},
        {id: 'payloadSize', title: 'PAYLOAD_BYTES'}, // ✅ METRIK THROUGHPUT DITAMBAHKAN
        {id: 'delayE2E', title: 'DELAY_E2E_MS'}
    ],
    append: fs.existsSync(pathFail)
});

// ================= DASHBOARD SERVER =================
server.listen(PORT_DASHBOARD, () => {
    console.log(`[DASHBOARD] Siap diakses pada http://localhost:${PORT_DASHBOARD}`);
    console.log(`[STATUS UJI] Mode: Murni MQTT QoS 1 | Percobaan Ke: ${NOMOR_PERCOBAAN}`);
});

io.on('connection', (socket) => {
    console.log(`[SOCKET.IO] Dashboard klien terhubung: ${socket.id}`);
});

// ================= MQTT SUBSCRIBER CLIENT =================
// Terhubung ke Eclipse Mosquitto yang berjalan di background
const mqttClient = mqtt.connect('mqtt://localhost:1883');

mqttClient.on('connect', () => {
    console.log('[JARINGAN] Terhubung ke Mosquitto Broker Lokal');
    mqttClient.subscribe('sensor/kebakaran', { qos: 1 }); // QoS 1 Sesuai Bab 3
});

mqttClient.on('message', async (topic, payloadMentah) => {
    try {
        // ✅ Ekstraksi ukuran bita (Bytes) secara akurat dari Buffer
        const payloadSize = Buffer.byteLength(payloadMentah);
        
        const data = JSON.parse(payloadMentah.toString());
        const waktuTibaServer = Date.now(); 
        
        // Kalkulasi Latensi
        const delayEndToEnd = waktuTibaServer - data.timestamp;

        // Mapping field eksplisit (Mencegah Prototype Pollution)
        const rekamLog = {
            seq: data.seq || 0,
            timestampESP: data.timestamp || 0,
            timestampServer: waktuTibaServer,
            suhu: data.suhu || 0,
            asap: data.asap || 0,
            api: data.api || 0,
            lat: data.lat || 0,
            lng: data.lng || 0,
            risiko: data.risiko || 0,
            status: data.status || 'UNKNOWN',
            cpuTime: data.cpuTime || 0,
            payloadSize: payloadSize, // ✅ DATA UKURAN DISIMPAN
            delayE2E: delayEndToEnd
        };

        // Tulis CSV & Update Dashboard
        await csvWriter.writeRecords([rekamLog]);
        io.emit('updateDashboard', rekamLog);

        console.log(`[MQTT MASUK] Seq: ${rekamLog.seq} | CPU+NET: ${rekamLog.cpuTime} us | Size: ${rekamLog.payloadSize} B | Delay: ${rekamLog.delayE2E} ms`);
        
    } catch (err) {
        console.error(`[ERROR] Gagal membedah JSON:`, err.message);
    }
});

// ================= GRACEFUL SHUTDOWN =================
process.on('SIGINT', () => {
    console.log('\n[SYSTEM] Menutup server...');
    mqttClient.end();
    server.close();
    process.exit(0);
});