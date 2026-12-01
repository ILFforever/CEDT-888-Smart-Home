/**
 * HTTPS Enforcement Middleware
 * Forces HTTPS for all routes EXCEPT IoT device endpoints
 *
 * Why: ESP32 devices have limited memory and can't handle SSL
 * Solution: Allow HTTP only for /api/v1/devices/* paths
 */
// Paths the Hub/doorbell boards call over plain HTTP (no TLS on the boards).
// Explicit list; user-facing routes (lock, unlock, face, nfc, auth...) stay HTTPS-only.
const iotPathPatterns = [
  /^\/api\/v1\/devices\/sensor-data$/,
  /^\/api\/v1\/devices\/amp\/status$/,
  /^\/api\/v1\/devices\/commands\/(pending|ack|manual-unlock)$/,
  /^\/api\/v1\/devices\/[^/]+\/command$/,          // hub -> doorbell camera/mic commands
  /^\/api\/v1\/devices\/[^/]+\/log$/,
  /^\/api\/v1\/devices\/[^/]+\/(status|info)\/device$/,
  /^\/api\/v1\/devices\/[^/]+\/sensor\/sensors\/device$/,
  /^\/api\/v1\/alerts\/device$/,
  /^\/api\/v1\/stream\/(camera|audio|snapshot|stats)(\/[^/]+)?$/,
  /^\/api\/v1\/voice\/[a-f0-9]{32}\.mp3$/               // voice clips fetched by the hub amplifier
];

const enforceHttpsExceptIoT = (req, res, next) => {
  // Skip HTTPS enforcement for IoT device endpoints
  const iotPaths = [
    '/api/v1/devices/heartbeat',
    '/api/v1/devices/sensor',
    '/api/v1/devices/warning',
    '/ws/stream'  // WebSocket for ESP32 streaming
  ];

  const isIoTEndpoint =
    iotPaths.some(path => req.path === path) ||
    iotPathPatterns.some(re => re.test(req.path));

  // Allow HTTP for IoT endpoints
  if (isIoTEndpoint) {
    return next();
  }

  // Check if request is already HTTPS
  const isHttps = req.secure ||
                  req.headers['x-forwarded-proto'] === 'https' ||
                  req.protocol === 'https';

  // For non-IoT endpoints, enforce HTTPS
  if (!isHttps && process.env.NODE_ENV === 'production') {
    const httpsUrl = `https://${req.headers.host}${req.url}`;
    console.log(`[Security] Redirecting HTTP → HTTPS: ${req.path}`);
    return res.redirect(301, httpsUrl);
  }

  next();
};

module.exports = enforceHttpsExceptIoT;
module.exports.iotPathPatterns = iotPathPatterns;
