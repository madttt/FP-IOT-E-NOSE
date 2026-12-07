const http = require('node:http');
const fs = require('node:fs');
const path = require('node:path');

const PORT = Number(process.env.PORT) || 3000;
const PUBLIC_DIR = path.join(__dirname, 'public');
const DATA_DIR = path.join(__dirname, 'data');
const JSON_FILE = path.join(DATA_DIR, 'enose_data.json');
const CSV_FILE = path.join(DATA_DIR, 'enose_log.csv');

const CSV_HEADER = 'No,Waktu,Label_Sampel,MQ2_S3_Volt,MQ3_S4_Volt,MQ8_S5_Volt,MQ4_S6_Volt,Relay,Sumber\n';

function ensureStorage() {
  if (!fs.existsSync(DATA_DIR)) {
    fs.mkdirSync(DATA_DIR, { recursive: true });
  }
  if (!fs.existsSync(JSON_FILE)) {
    fs.writeFileSync(JSON_FILE, '[]', 'utf8');
  }
  if (!fs.existsSync(CSV_FILE)) {
    fs.writeFileSync(CSV_FILE, '\uFEFF' + CSV_HEADER, 'utf8');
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
  return [
    entry.id,
    escapeCsv(entry.timestamp),
    escapeCsv(entry.label),
    Number(entry.mq2).toFixed(3),
    Number(entry.mq3).toFixed(3),
    Number(entry.mq8).toFixed(3),
    Number(entry.mq4).toFixed(3),
    entry.relay ? 'ON' : 'OFF',
    escapeCsv(entry.source || 'ESP32')
  ].join(',') + '\n';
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
  const entry = {
    id: nextId,
    timestamp: formatLocalTimestamp(),
    label: String(payload.label || 'Pengamatan').trim().slice(0, 60) || 'Pengamatan',
    mq2: Number(payload.mq2),
    mq3: Number(payload.mq3),
    mq8: Number(payload.mq8),
    mq4: Number(payload.mq4),
    relay: Boolean(payload.relay),
    source: String(payload.source || 'ESP32')
  };

  if ([entry.mq2, entry.mq3, entry.mq8, entry.mq4].some((v) => Number.isNaN(v))) {
    throw new Error('Nilai sensor tidak valid');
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
        storageFile: path.relative(__dirname, JSON_FILE),
        csvFile: path.relative(__dirname, CSV_FILE),
        readings
      });
    }

    // API: Simpan 1 baris pengamatan baru
    if (req.method === 'POST' && pathname === '/api/readings') {
      const payload = await readJsonBody(req);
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
      const filename = `enose_pengamatan_${formatFileTimestamp()}.csv`;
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
  console.log(` E-Nose Dashboard aktif di: http://localhost:${PORT}`);
  console.log(` Penyimpanan JSON : ${JSON_FILE}`);
  console.log(` Penyimpanan CSV  : ${CSV_FILE}`);
  console.log(' Tekan Ctrl+C untuk menghentikan server.');
  console.log('====================================================');
});
