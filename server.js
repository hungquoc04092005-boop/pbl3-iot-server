/*
  Server HTTP nhận dữ liệu cảm biến từ ESP32 (Cloud Deploy + Aiven MySQL)
  + Gửi cảnh báo qua Telegram (có chống spam)
*/

const express = require("express");
const cors = require("cors");
const path = require("path");
const mysql = require("mysql2/promise");

const app = express();
const PORT = process.env.PORT || 3000;

// ---------------- CẤU HÌNH KẾT NỐI MYSQL AIVEN ----------------
const DB_HOST = process.env.DB_HOST || "pbl3-hungquoc0492005-1972.b.aivencloud.com";
const DB_PORT = process.env.DB_PORT || 12850;
const DB_USER = process.env.DB_USER || "avnadmin";
const DB_PASSWORD = process.env.DB_PASSWORD || "";
const DB_NAME = process.env.DB_NAME || "defaultdb";
// -------------------------------------------------------------

// ---------------- CẤU HÌNH TELEGRAM ----------------
// Đặt TG_BOT_TOKEN và TG_CHAT_ID trong Environment của Render
// Tự xóa mọi khoảng trắng / xuống dòng thừa nếu lỡ dán sai
const TG_BOT_TOKEN = (process.env.TG_BOT_TOKEN || "").replace(/\s+/g, "");
const TG_CHAT_ID = (process.env.TG_CHAT_ID || "").replace(/\s+/g, "");
const ALERT_COOLDOWN = 1 * 60 * 1000; // 5 phút giữa 2 lần gửi
let lastAlertTime = 0;
let sendingAlert = false;

console.log(
  `Telegram: do dai token = ${TG_BOT_TOKEN.length} (chuan 46), co dau ":" = ${TG_BOT_TOKEN.includes(":")}, chat id = ${TG_CHAT_ID}`
);

async function sendTelegram(text) {
  if (!TG_BOT_TOKEN || !TG_CHAT_ID) {
    console.error("Chua cau hinh TG_BOT_TOKEN / TG_CHAT_ID tren Render");
    return false;
  }
  try {
    const res = await fetch(
      `https://api.telegram.org/bot${TG_BOT_TOKEN}/sendMessage`,
      {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ chat_id: TG_CHAT_ID, text }),
      }
    );
    if (!res.ok) {
      console.error("Telegram loi:", await res.text());
      return false;
    }
    console.log("Da gui canh bao Telegram");
    return true;
  } catch (err) {
    console.error("Khong gui duoc Telegram:", err.message);
    return false;
  }
}

// ESP32 có thể gửi true / 1 / "true" / "1" đều được tính là cảnh báo
function isAlert(v) {
  return v === true || v === 1 || v === "true" || v === "1";
}

// Server tự kiểm tra ngưỡng (giống ngưỡng trên web dashboard)
// Giá trị 0 / null được coi là mất tín hiệu nên bỏ qua
function checkThresholds(b) {
  const hr = Number(b.heartRate);
  const spo2 = Number(b.spo2);
  const bt = Number(b.bodyTemp);
  const rt = Number(b.roomTemp);
  const hu = Number(b.humidity);
  const reasons = [];

  if (hr > 0 && (hr < 60 || hr > 120)) reasons.push(`Nhịp tim bất thường (${hr} bpm)`);
  if (spo2 > 0 && spo2 < 92) reasons.push(`SpO2 thấp (${spo2}%)`);
  if (bt > 0 && bt < 34) reasons.push(`Nhiệt độ cơ thể thấp (${bt}°C)`);
  if (bt > 37.5) reasons.push(`Nhiệt độ cơ thể cao (${bt}°C)`);
  if (rt > 0 && (rt < 20 || rt > 32)) reasons.push(`Nhiệt độ phòng bất thường (${rt}°C)`);
  if (hu > 0 && (hu < 30 || hu > 80)) reasons.push(`Độ ẩm bất thường (${hu}%)`);

  return reasons;
}
// -------------------------------------------------------------

app.use(cors());
app.use(express.json());
app.use(express.static(path.join(__dirname, "public")));

let pool;

async function initDB() {
  pool = mysql.createPool({
    host: DB_HOST,
    port: Number(DB_PORT),
    user: DB_USER,
    password: DB_PASSWORD,
    database: DB_NAME,
    ssl: {
      rejectUnauthorized: false
    },
    waitForConnections: true,
    connectionLimit: 10,
  });

  const conn = await pool.getConnection();
  console.log("Da ket noi MySQL Aiven thanh cong -> database:", DB_NAME);

  // TỰ ĐỘNG TẠO BẢNG SENSOR_DATA NẾU CHƯA CÓ
  await conn.execute(`
    CREATE TABLE IF NOT EXISTS sensor_data (
      id           INT AUTO_INCREMENT PRIMARY KEY,
      group_name   VARCHAR(100),
      heart_rate   INT,
      spo2         INT,
      body_temp    FLOAT,
      room_temp    FLOAT,
      humidity     FLOAT,
      alert_status TINYINT(1) DEFAULT 0,
      received_at  DATETIME DEFAULT CURRENT_TIMESTAMP
    )
  `);
  console.log("Da kiem tra va khoi tao bang sensor_data san sang!");
  conn.release();
}

// ---------- API: ESP32 gửi dữ liệu tới đây (POST) ----------
app.post("/api/sensor-data", async (req, res) => {
  const b = req.body || {};
  const reasons = checkThresholds(b);
  const alertOn = isAlert(b.alert) || reasons.length > 0;
  try {
    await pool.execute(
      `INSERT INTO sensor_data
        (group_name, heart_rate, spo2, body_temp, room_temp, humidity, alert_status)
       VALUES (?, ?, ?, ?, ?, ?, ?)`,
      [
        b.group ?? null,
        b.heartRate ?? null,
        b.spo2 ?? null,
        b.bodyTemp ?? null,
        b.roomTemp ?? null,
        b.humidity ?? null,
        alertOn ? 1 : 0,
      ]
    );

    console.log(
      `[${new Date().toISOString()}] Da luu vao MySQL Aiven: HR=${b.heartRate}, SpO2=${b.spo2}, ` +
      `BodyTemp=${b.bodyTemp}, RoomTemp=${b.roomTemp}, Humidity=${b.humidity}, Alert=${b.alert}`
    );

    // ---- GỬI CẢNH BÁO TELEGRAM (chống spam 5 phút) ----
    if (alertOn) {
      const now = Date.now();
      if (!sendingAlert && now - lastAlertTime > ALERT_COOLDOWN) {
        sendingAlert = true;
        const msg =
          `🚨 CẢNH BÁO SỨC KHỎE!\n` +
          `Lý do: ${reasons.length ? reasons.join("; ") : "ESP32 báo cảnh báo"}\n` +
          `Nhóm: ${b.group ?? "N/A"}\n` +
          `❤️ Nhịp tim: ${b.heartRate ?? "N/A"} bpm\n` +
          `🩸 SpO2: ${b.spo2 ?? "N/A"} %\n` +
          `🌡️ Nhiệt độ cơ thể: ${b.bodyTemp ?? "N/A"} °C\n` +
          `🏠 Nhiệt độ phòng: ${b.roomTemp ?? "N/A"} °C\n` +
          `💧 Độ ẩm: ${b.humidity ?? "N/A"} %`;
        // không await để ESP32 nhận phản hồi nhanh
        // chỉ bắt đầu tính 5 phút chống spam khi gửi THÀNH CÔNG
        sendTelegram(msg).then((ok) => {
          if (ok) lastAlertTime = Date.now();
          sendingAlert = false;
        });
      }
    }

    res.json({ status: "ok" });
  } catch (err) {
    console.error("Loi ghi MySQL:", err.message);
    res.status(500).json({ status: "error", message: err.message });
  }
});

// ---------- API: web dashboard lấy danh sách 200 bản ghi ----------
app.get("/api/sensor-data", async (req, res) => {
  try {
    const [rows] = await pool.query(
      `SELECT
         group_name   AS \`group\`,
         heart_rate   AS heartRate,
         spo2,
         body_temp    AS bodyTemp,
         room_temp    AS roomTemp,
         humidity,
         alert_status AS alert,
         received_at  AS receivedAt
       FROM sensor_data
       ORDER BY id DESC
       LIMIT 200`
    );
    res.json(rows);
  } catch (err) {
    console.error("Loi doc MySQL:", err.message);
    res.status(500).json({ status: "error", message: err.message });
  }
});

// Endpoint UptimeRobot ping chống ngủ đông
app.get("/ping", (req, res) => {
  res.send("PONG");
});

initDB()
  .then(() => {
    app.listen(PORT, "0.0.0.0", () => {
      console.log(`Server dang chay tren cong: ${PORT}`);
    });
  })
  .catch((err) => {
    console.error("KHONG KET NOI DUOC MYSQL AIVEN:", err.message);
    process.exit(1);
  });
