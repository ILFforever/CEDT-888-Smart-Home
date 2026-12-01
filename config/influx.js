/**
 * InfluxDB (time-series DB) for sensor readings.
 *
 * Every sensor reading is written here at full resolution. Firestore still
 * keeps the "current" document for live display; this is the history store
 * used for graphs (GET /devices/:id/sensors/readings).
 *
 * Enabled only when INFLUX_URL, INFLUX_TOKEN, INFLUX_ORG and INFLUX_BUCKET are
 * all set. Otherwise every function is a no-op / returns null so the app runs
 * unchanged (local dev, tests, Fly).
 */
const { InfluxDB, Point } = require('@influxdata/influxdb-client');

const MEASUREMENT = 'sensor';

let writeApi = null;
let queryApi = null;
let bucket = null;

const initInflux = () => {
  const { INFLUX_URL, INFLUX_TOKEN, INFLUX_ORG, INFLUX_BUCKET } = process.env;
  if (!INFLUX_URL || !INFLUX_TOKEN || !INFLUX_ORG || !INFLUX_BUCKET) {
    console.log('[Influx] Not configured - time-series writes disabled');
    return false;
  }

  const client = new InfluxDB({ url: INFLUX_URL, token: INFLUX_TOKEN });
  bucket = INFLUX_BUCKET;
  // Batches points and flushes every 5s; failed batches are retried.
  writeApi = client.getWriteApi(INFLUX_ORG, INFLUX_BUCKET, 'ms', {
    batchSize: 500,
    flushInterval: 5000,
    maxRetries: 3,
  });
  queryApi = client.getQueryApi(INFLUX_ORG);
  console.log(`[Influx] ✓ Enabled (${INFLUX_URL}, bucket "${INFLUX_BUCKET}")`);
  return true;
};

const isInfluxEnabled = () => writeApi !== null;

/**
 * Queue one sensor reading. Numeric values become float fields (always float,
 * so an int-then-float value never causes a field type conflict). Booleans,
 * strings and nested objects are skipped - they are flags, not measurements.
 * Never throws: a TSDB problem must not break the Firestore path.
 */
const writeSensorReading = (deviceId, deviceType, data, timestampMs) => {
  if (!writeApi || !deviceId || !data) return false;
  try {
    const point = new Point(MEASUREMENT)
      .tag('device_id', String(deviceId))
      .tag('device_type', String(deviceType || 'sensor'))
      .timestamp(new Date(timestampMs || Date.now()));

    let fields = 0;
    for (const [key, value] of Object.entries(data)) {
      if (typeof value === 'number' && Number.isFinite(value)) {
        point.floatField(key, value);
        fields++;
      }
    }
    if (fields === 0) return false;

    writeApi.writePoint(point);
    return true;
  } catch (err) {
    console.error('[Influx] ✗ Failed to queue point:', err.message);
    return false;
  }
};

/**
 * Averaged readings for one device, oldest first, one row per time window:
 * [{ timestamp: ISO string, temperature: 25.1, humidity: 60.2, ... }]
 * Returns null when Influx is disabled (caller falls back to Firestore).
 */
const querySensorReadings = async (deviceId, hours, windowMinutes, limit) => {
  if (!queryApi) return null;

  // Values go into the Flux script, so only accept safe characters/integers.
  if (!/^[A-Za-z0-9_-]+$/.test(deviceId)) throw new Error('invalid device_id');
  const h = Math.max(1, Math.min(720, parseInt(hours, 10) || 24));
  const w = Math.max(1, parseInt(windowMinutes, 10) || 5);
  const n = Math.max(1, Math.min(5000, parseInt(limit, 10) || 500));

  const flux = `
from(bucket: "${bucket}")
  |> range(start: -${h}h)
  |> filter(fn: (r) => r._measurement == "${MEASUREMENT}" and r.device_id == "${deviceId}")
  |> aggregateWindow(every: ${w}m, fn: mean, createEmpty: false)
  |> pivot(rowKey: ["_time"], columnKey: ["_field"], valueColumn: "_value")
  |> group()
  |> sort(columns: ["_time"])
  |> limit(n: ${n})`;

  const rows = await queryApi.collectRows(flux);
  return rows.map((row) => {
    const reading = { timestamp: new Date(row._time).toISOString() };
    for (const [key, value] of Object.entries(row)) {
      if (key.startsWith('_') || ['result', 'table', 'device_id', 'device_type'].includes(key)) continue;
      if (typeof value === 'number') reading[key] = Math.round(value * 100) / 100;
    }
    return reading;
  });
};

/** Flush pending points (call on shutdown). */
const closeInflux = async () => {
  if (!writeApi) return;
  try {
    await writeApi.close();
    console.log('[Influx] Flushed and closed');
  } catch (err) {
    console.error('[Influx] ✗ Error on close:', err.message);
  }
};

module.exports = {
  initInflux,
  isInfluxEnabled,
  writeSensorReading,
  querySensorReadings,
  closeInflux,
};
