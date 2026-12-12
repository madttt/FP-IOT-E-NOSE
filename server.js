const http = require('node:http');
const fs = require('node:fs');
const path = require('node:path');

const PORT = Number(process.env.PORT) || 3000;
const PUBLIC_DIR = path.join(__dirname, 'public');
const DATA_DIR = path.join(__dirname, 'data');
const JSON_FILE = path.join(DATA_DIR, 'enose_data.json');
const CSV_FILE = path.join(DATA_DIR, 'enose_log.csv');

// ============================================================
// KONFIGURASI KOLOM CSV DHT22 (SUHU °C & KELEMBAPAN %)
// ============================================================
const ENABLE_DHT22_COLUMNS = true;

// Mapping PCB E-NOSE 6 MQ V1.0 (5 Sensor Aktif, S5 Kosong) + DHT22:
// S1=MQ2, S2=MQ3, S3=MQ4, S4=MQ135, S6=MQ8, DHT22=Suhu (°C) & Kelembapan (%)
const ALLOWED_PHASES = new Set(['baseline', 'sampling', 'flushing']);
const CSV_HEADER = ENABLE_DHT22_COLUMNS
  ? 'No,Waktu,Label_Sampel,Fase,MQ2_S1_Volt,MQ3_S2_Volt,MQ4_S3_Volt,MQ135_S4_Volt,MQ8_S6_Volt,Suhu_C,Kelembapan_Persen,Relay,Sumber\n'
  : 'No,Waktu,Label_Sampel,Fase,MQ2_S1_Volt,MQ3_S2_Volt,MQ4_S3_Volt,MQ135_S4_Volt,MQ8_S6_Volt,Relay,Sumber\n';

function formatNumber(val, decimals = 3) {
  if (val === null || val === undefined || val === '') return '';
  const n = Number(val);
  return Number.isFinite(n) ? n.toFixed(decimals) : '';
}

function escapeCsv(val) {
  const s = String(val ?? '');
  if (s.includes(',') || s.includes('"') || s.includes('\n')) {
    return `"${s.replace(/"/g, '""')}"`;
  }
  return s;
}

function formatLocalTimestamp(date = new Date()) {
  const pad = (n) => String(n).padStart(2, '0');
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())} ` +
         `${pad(date.getHours())}:${pad(date.getMinutes())}:${pad(date.getSeconds())}`;
}

function formatFileTimestamp(date = new Date()) {
  const pad = (n) => String(n).padStart(2, '0');
  return `${date.getFullYear()}${pad(date.getMonth() + 1)}${pad(date.getDate())}_` +
         `${pad(date.getHours())}${pad(date.getMinutes())}${pad(date.getSeconds())}`;
}

function entryToCsvRow(entry) {
  const cols = [
    entry.id,
    escapeCsv(entry.timestamp),
    escapeCsv(entry.label),
    escapeCsv(entry.phase || ''),
    formatNumber(entry.mq2, 3),
    formatNumber(entry.mq3, 3),
    formatNumber(entry.mq4, 3),
    formatNumber(entry.mq135, 3),
    formatNumber(entry.mq8, 3)
  ];

  // [OPSIONAL - BELUM DIPASANG] Kolom suhu & kelembapan DHT22
  if (ENABLE_DHT22_COLUMNS) {
    cols.push(formatNumber(entry.temp, 1));
    cols.push(formatNumber(entry.hum, 1));
  }

  cols.push(entry.relay ? 'ON' : 'OFF');
  cols.push(escapeCsv(entry.source || 'ESP32'));
  return cols.join(',') + '\n';
}

function ensureStorage() {
  if (!fs.existsSync(DATA_DIR)) {
    fs.mkdirSync(DATA_DIR, { recursive: true });
  }
  if (!fs.existsSync(JSON_FILE)) {
    fs.writeFileSync(JSON_FILE, '[]', 'utf8');
  }
  if (!fs.existsSync(CSV_FILE)) {
    fs.writeFileSync(CSV_FILE, '\uFEFF' + CSV_HEADER, 'utf8');
    return;
  }

  // Sinkronkan header CSV otomatis jika skema berubah (misal dari 4-MQ ke 5-MQ)
  try {
    const firstLine = fs.readFileSync(CSV_FILE, 'utf8').replace(/^\uFEFF/, '').split(/\r?\n/)[0] || '';
    if (firstLine.trim() !== CSV_HEADER.trim()) {
      const raw = fs.readFileSync(JSON_FILE, 'utf8');
      const parsed = JSON.parse(raw);
      const readings = Array.isArray(parsed) ? parsed : [];
      const csvBody = readings.map(entryToCsvRow).join('');
      fs.writeFileSync(CSV_FILE, '\uFEFF' + CSV_HEADER + csvBody, 'utf8');
    }
  } catch {
    // Abaikan jika file sedang kosong/belum valid
  }
}

function loadReadings() {
  ensureStorage();
  try {
    const raw = fs.readFileSync(JSON_FILE, 'utf8');
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? parsed : [];
  } catch {
    return [];
  }
}

function saveReadings(readings) {
  ensureStorage();
  fs.writeFileSync(JSON_FILE, JSON.stringify(readings, null, 2), 'utf8');
  const csvBody = readings.map(entryToCsvRow).join('');
  fs.writeFileSync(CSV_FILE, '\uFEFF' + CSV_HEADER + csvBody, 'utf8');
}

function appendReading(payload) {
  const readings = loadReadings();
  const nextId = readings.length > 0 ? readings[readings.length - 1].id + 1 : 1;
  const rawPhase = String(payload.phase || '').trim().toLowerCase();
  const phase = ALLOWED_PHASES.has(rawPhase) ? rawPhase : 'baseline';
  const entry = {
    id: nextId,
    timestamp: formatLocalTimestamp(),
    label: String(payload.label || 'Pengamatan').trim().slice(0, 80) || 'Pengamatan',
    phase,
    mq2: Number(payload.mq2),
    mq3: Number(payload.mq3),
    mq4: Number(payload.mq4),
    mq135: Number(payload.mq135),
    mq8: Number(payload.mq8),
    relay: Boolean(payload.relay),
    source: String(payload.source || 'ESP32')
  };

  if ([entry.mq2, entry.mq3, entry.mq4, entry.mq135, entry.mq8].some((v) => !Number.isFinite(v))) {
    throw new Error('Nilai 5 sensor MQ (MQ-2, MQ-3, MQ-4, MQ-135, MQ-8) tidak valid');
  }

  // [OPSIONAL - BELUM DIPASANG] Simpan data DHT22 jika tersedia dari ESP32
  if (payload.temp !== undefined && payload.temp !== null && payload.temp !== '') {
    const t = Number(payload.temp);
    if (Number.isFinite(t) && t > -100) entry.temp = t;
  }
  if (payload.hum !== undefined && payload.hum !== null && payload.hum !== '') {
    const h = Number(payload.hum);
    if (Number.isFinite(h) && h >= 0 && h <= 100) entry.hum = h;
  }

  readings.push(entry);
  fs.writeFileSync(JSON_FILE, JSON.stringify(readings, null, 2), 'utf8');
  fs.appendFileSync(CSV_FILE, entryToCsvRow(entry), 'utf8');
  return { entry, totalCount: readings.length };
}

function sendJson(res, statusCode, obj) {
  const body = JSON.stringify(obj);
  res.writeHead(statusCode, {
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'no-store'
  });
  res.end(body);
}

function readJsonBody(req) {
  return new Promise((resolve, reject) => {
    let raw = '';
    req.on('data', (chunk) => {
      raw += chunk;
      if (raw.length > 1e6) {
        req.destroy();
        reject(new Error('Body terlalu besar'));
      }
    });
    req.on('end', () => {
      try {
        resolve(raw ? JSON.parse(raw) : {});
      } catch {
        reject(new Error('Format JSON tidak valid'));
      }
    });
    req.on('error', reject);
  });
}

const MIME_TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png'
};

const server = http.createServer(async (req, res) => {
  const urlObj = new URL(req.url, `http://${req.headers.host}`);
  const pathname = urlObj.pathname;

  try {
    // API: Ambil data tersimpan
    if (req.method === 'GET' && pathname === '/api/readings') {
      const all = loadReadings();
      const limitParam = Number(urlObj.searchParams.get('limit'));
      const readings = limitParam > 0 ? all.slice(-limitParam) : all;
      return sendJson(res, 200, {
        totalCount: all.length,
        dht22ColumnsEnabled: ENABLE_DHT22_COLUMNS,
        storageFile: path.relative(__dirname, JSON_FILE),
        csvFile: path.relative(__dirname, CSV_FILE),
        readings
      });
    }

    // API: Simpan 1 baris pengamatan baru (hanya jika relay ON)
    if (req.method === 'POST' && pathname === '/api/readings') {
      const payload = await readJsonBody(req);
      if (!payload.relay) {
        const currentCount = loadReadings().length;
        return sendJson(res, 200, {
          ok: true,
          skipped: true,
          reason: 'Relay OFF — data tidak dimasukkan ke log',
          totalCount: currentCount
        });
      }
      const { entry, totalCount } = appendReading(payload);
      return sendJson(res, 201, { ok: true, totalCount, entry });
    }

    // API: Reset semua data tersimpan
    if (req.method === 'DELETE' && pathname === '/api/readings') {
      saveReadings([]);
      return sendJson(res, 200, { ok: true, totalCount: 0 });
    }

    // API: Ekspor seluruh tabel data ke berkas CSV
    if (req.method === 'GET' && pathname === '/api/export.csv') {
      const all = loadReadings();
      const csvContent = '\uFEFF' + CSV_HEADER + all.map(entryToCsvRow).join('');
      const filename = `enose_telur_${formatFileTimestamp()}.csv`;
      res.writeHead(200, {
        'Content-Type': 'text/csv; charset=utf-8',
        'Content-Disposition': `attachment; filename="${filename}"`,
        'Cache-Control': 'no-store'
      });
      return res.end(csvContent);
    }

    // Static files (public/)
    if (req.method === 'GET') {
      const safePath = pathname === '/' ? '/index.html' : pathname;
      const fullPath = path.normalize(path.join(PUBLIC_DIR, safePath));
      if (!fullPath.startsWith(PUBLIC_DIR) || !fs.existsSync(fullPath)) {
        res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
        return res.end('404 Not Found');
      }
      const ext = path.extname(fullPath).toLowerCase();
      res.writeHead(200, {
        'Content-Type': MIME_TYPES[ext] || 'application/octet-stream',
        'Cache-Control': 'no-store'
      });
      return fs.createReadStream(fullPath).pipe(res);
    }

    res.writeHead(405, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('Method Not Allowed');
  } catch (err) {
    sendJson(res, 400, { ok: false, error: err.message });
  }
});

ensureStorage();

server.listen(PORT, '127.0.0.1', () => {
  console.log('====================================================');
  console.log(` E-Nose 5-MQ + DHT22 Dashboard aktif di: http://127.0.0.1:${PORT}`);
  console.log(` Penyimpanan JSON : ${JSON_FILE}`);
  console.log(` Penyimpanan CSV  : ${CSV_FILE}`);
  console.log(` Kolom DHT22 CSV  : ${ENABLE_DHT22_COLUMNS ? 'AKTIF (Suhu °C & Kelembapan %)' : 'NONAKTIF'}`);
  console.log(' Tekan Ctrl+C untuk menghentikan server.');
  console.log('====================================================');
});
