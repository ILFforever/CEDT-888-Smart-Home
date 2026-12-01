const enforce = require('../middleware/httpsEnforcement');

function run(path, { proto = 'http' } = {}) {
  const req = { path, url: path, headers: { host: 'x.example', 'x-forwarded-proto': proto }, secure: false, protocol: proto };
  let redirected = null, nexted = false;
  const res = { redirect: (c, u) => { redirected = [c, u]; } };
  enforce(req, res, () => { nexted = true; });
  return { redirected, nexted };
}

describe('enforceHttpsExceptIoT (production)', () => {
  const old = process.env.NODE_ENV;
  beforeAll(() => { process.env.NODE_ENV = 'production'; });
  afterAll(() => { process.env.NODE_ENV = old; });

  it.each([
    '/api/v1/devices/heartbeat', '/api/v1/devices/sensor-data', '/api/v1/devices/amp/status',
    '/api/v1/devices/commands/pending', '/api/v1/devices/commands/ack',
    '/api/v1/devices/db_001/command', '/api/v1/devices/hb_001/log',
    '/api/v1/devices/db_001/status/device', '/api/v1/devices/hb_001/sensor/sensors/device',
    '/api/v1/alerts/device', '/api/v1/stream/camera/db_001', '/api/v1/stream/audio/db_001',
    '/api/v1/stream/snapshot/db_001', '/api/v1/stream/stats/db_001', '/api/v1/stream/stats', '/ws/stream'
  ])('allows plain HTTP for %s', (p) => {
    expect(run(p).nexted).toBe(true);
  });

  it.each([
    '/info', '/api/v1/alerts', '/api/v1/devices/dl_001/unlock', '/api/v1/devices/dl_001/lock',
    '/api/v1/devices/nfc/register/initiate', '/api/v1/devices/db_001/face/enroll', '/api/v1/auth/login'
  ])('still redirects %s to HTTPS', (p) => {
    const r = run(p);
    expect(r.redirected[0]).toBe(301);
    expect(r.nexted).toBe(false);
  });

  it('passes HTTPS through', () => {
    expect(run('/info', { proto: 'https' }).nexted).toBe(true);
  });
});
