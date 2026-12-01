const express = require('express');
const dotenv = require('dotenv');
const cookieParser = require('cookie-parser');
const connectDB = require('./config/db');
const { initializeFirebase } = require('./config/firebase');
const { initMQTT, initMQTTSubscriber } = require('./config/mqtt');
const { processRoomSensorData } = require('./controllers/devices');
const { initInflux, closeInflux } = require('./config/influx');
const enforceHttpsExceptIoT = require('./middleware/httpsEnforcement');
const cors = require('cors');
const { initWebSocketServer } = require('./services/websocketStream');

// Load env vars
dotenv.config();

const app = express();

app.use(cors({
  origin: true, // Reflect the request origin, as it comes from the browser
  credentials: true,
}));

// Enforce HTTPS for all routes except IoT device endpoints
app.use(enforceHttpsExceptIoT);

// Body parser with increased limits for ESP32 uploads
// Raw body parser for audio streaming (must come before JSON parser)
// Note: This applies to all /devices/:device_id/stream/audio routes
app.use('/api/v1/devices/*/stream/audio', express.raw({ type: 'application/octet-stream', limit: '10kb' }));
app.use(express.json({ limit: '10mb' }));
app.use(express.urlencoded({ extended: true, limit: '10mb' }));

// Cookie parser
app.use(cookieParser());

// Import route files
const auth = require('./routes/auth');
const devices = require('./routes/devices');
const streaming = require('./routes/streaming');
const alerts = require('./routes/alerts');
const voice = require('./routes/voice');

// Mount routers
app.use('/api/v1/auth', auth);
app.use('/api/v1/devices', devices);
app.use('/api/v1', streaming); // Streaming endpoints (stream/* and devices/doorbell/*-stream)
app.use('/api/v1/alerts', alerts);
app.use('/api/v1/voice', voice);

app.get('/info', (req, res) => {
  res.send('Arduino-888-SmartHome is running!');
});

// Connect external services and start listening. Only runs when this file is
// executed directly (node server.js); tests import `app` without side effects.
const start = () => {
  // Connect to database
  connectDB();

  // Initialize Firebase
  initializeFirebase();

  // Initialize MQTT client (publishes events/commands)
  initMQTT();

  // Sensor telemetry arrives over MQTT (smarthome/sensors/<device_id>) and is
  // stored the same way as the HTTP /sensor-data route
  initMQTTSubscriber(processRoomSensorData);

  // Initialize InfluxDB time-series store (no-op if INFLUX_* env vars are unset)
  initInflux();

  const PORT = process.env.PORT || 5000;

  const server = app.listen(PORT, () => {
    console.log(`Server running in ${process.env.NODE_ENV} mode on port ${PORT}`);
  });

  // Initialize WebSocket server for device streaming
  initWebSocketServer(server);

  // Handle unhandled promise rejections
  process.on('unhandledRejection', (err, promise) => {
    console.log(`Error: ${err.message}`);
    // Close server & exit process
    server.close(() => process.exit(1));
  });

  // Graceful shutdown
  const shutdown = (signal) => {
    console.log(`${signal} received, shutting down gracefully...`);
    server.close(async () => {
      await closeInflux();
      console.log('Server closed');
      process.exit(0);
    });
  };
  process.on('SIGTERM', () => shutdown('SIGTERM'));
  process.on('SIGINT', () => shutdown('SIGINT'));

  return server;
};

if (require.main === module) {
  start();
}

module.exports = app;
