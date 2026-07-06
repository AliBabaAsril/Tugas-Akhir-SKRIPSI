const express = require('express');
const http = require('http');
const { Server } = require('socket.io');
const fs = require('fs');
const path = require('path');
const createCsvWriter = require('csv-writer').createObjectCsvWriter;
const coap = require('coap');

// ================= KONFIGURASI =================
const NOMOR_PERCOBAAN = process.env.PERCOBAAN || 12;
const PORT_DASHBOARD = process.env.PORT_DASHBOARD || 3000;
const PORT_COAP = process.env.PORT_COAP || 5683;

const app = express();
app.use(express.static(path.join(__dirname, 'public')));

const server = http.createServer(app);
const io = new Server(server, { cors: { origin: "*" } });

// ================= INISIALISASI CSV WRITER =================
const pathFail = path.join(__dirname, `log_coap_percobaan${NOMOR_PERCOBAAN}.csv`);
const csvWriter = createCsvWriter({
    path: pathFail,
    header: [
        { id: 'seq', title: 'SEQUENCE' },
        { id: 'timestampESP', title: 'TIMESTAMP_ESP' },
        { id: 'timestampServer', title: 'TIMESTAMP_SERVER' },
        { id: 'suhu', title: 'SUHU' },
        { id: 'asap', title: 'ASAP_ADC' },
        { id: 'api', title: 'API_ADC' },
        { id: 'lat', title: 'LATITUDE' },
        { id: 'lng', title: 'LONGITUDE' },
        { id: 'risiko', title: 'RISIKO_FUZZY' },
        { id: 'status', title: 'STATUS' },
        {id: 'cpuTime', title: 'EXEC_TOTAL_US'},
        { id: 'payloadSize', title: 'PAYLOAD_BYTES' },
        { id: 'delayE2E', title: 'DELAY_E2E_MS' }
    ],
    append: fs.existsSync(pathFail)
});

// ================= DASHBOARD SERVER =================
server.listen(PORT_DASHBOARD, () => {
    console.log(`[DASHBOARD] Siap diakses pada http://localhost:${PORT_DASHBOARD}`);
    console.log(`[STATUS UJI] Mode: CoAP CON | Percobaan Ke: ${NOMOR_PERCOBAAN}`);
});

io.on('connection', (socket) => {
    console.log(`[SOCKET.IO] Dashboard klien terhubung: ${socket.id}`);
});

// ================= COAP SERVER =================
const coapServer = coap.createServer();

coapServer.listen(PORT_COAP, () => {
    console.log(`[JARINGAN] CoAP Server lokal aktif (Port ${PORT_COAP})`);
});

coapServer.on('request', (req, res) => {
    if (req.method === 'PUT' && req.url === '/api/data') {
        let bufferMuatan = [];

        req.on('error', (err) => {
            console.error(`[CoAP ERROR] Stream gagal:`, err.message);
            res.statusCode = '5.00';
            res.end('Stream Error');
        });

        req.on('data', (chunk) => { 
            bufferMuatan.push(chunk); 
        });
        
        req.on('end', async () => {
            try {
                const payloadMentah = Buffer.concat(bufferMuatan);
                const data = JSON.parse(payloadMentah.toString());
                const waktuTibaServer = Date.now(); 
                
                const delayEndToEnd = waktuTibaServer - data.timestamp;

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
                    payloadSize: payloadMentah.length,
                    delayE2E: delayEndToEnd
                };

                await csvWriter.writeRecords([rekamLog]);
                io.emit('updateDashboard', rekamLog);

                console.log(`[CoAP MASUK] Seq: ${rekamLog.seq} | CPU+NET: ${rekamLog.cpuTime} us | Size: ${rekamLog.payloadSize} B | Delay: ${rekamLog.delayE2E} ms`);
                
                // Balasan ACK (CON akan menerima ini)
                res.statusCode = '2.01'; 
                res.end('ACK');
                
            } catch (err) {
                console.error(`[ERROR] Gagal membedah JSON:`, err.message);
                res.statusCode = '5.00';
                res.end('Error processing data');
            }
        });
    } else {
        res.statusCode = '4.04';
        res.end('Not Found');
    }
});

// ================= GRACEFUL SHUTDOWN =================
process.on('SIGINT', () => {
    console.log('\n[SYSTEM] Menutup server...');
    coapServer.close();
    server.close();
    process.exit(0);
});