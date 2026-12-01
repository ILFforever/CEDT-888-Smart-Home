const mockGetFirestore = jest.fn();
jest.mock('../config/firebase', () => ({ getFirestore: mockGetFirestore }));
jest.mock('../models/User', () => ({ findById: jest.fn() }));

const jwt = require('jsonwebtoken');
const User = require('../models/User');
const { protectUserOrDevice } = require('../middleware/auth');

const HUB_TOKEN = 'a'.repeat(64);

// devices: { id: data } ; the caller (hb_001 / db_001) and the target are both looked up
function mockDevices(map) {
  mockGetFirestore.mockReturnValue({
    collection: () => ({
      doc: (id) => ({ get: async () => ({ exists: !!map[id], data: () => map[id] }) })
    })
  });
}
function mockDevice(data) {
  mockDevices({ hb_001: data, db_001: data, dl_001: { type: 'actuator' }, ss_001: { type: 'sensor' } });
}

function run(req, target = 'db_001') {
  return new Promise((resolve) => {
    const res = {
      statusCode: 200,
      status(c) { this.statusCode = c; return this; },
      json(b) { resolve({ status: this.statusCode, body: b, next: false }); return this; }
    };
    protectUserOrDevice({ cookies: {}, body: {}, params: { device_id: target }, query: {}, headers: {}, ...req }, res,
      () => resolve({ status: 200, next: true }));
  });
}

beforeAll(() => { process.env.JWT_SECRET = 'test-secret'; });
beforeEach(() => jest.clearAllMocks());

describe('protectUserOrDevice', () => {
  it('401 with no token', async () => {
    expect((await run({})).status).toBe(401);
  });

  it('accepts a valid user JWT for any action', async () => {
    User.findById.mockResolvedValue({ id: 'u1' });
    const t = jwt.sign({ id: 'u1' }, 'test-secret');
    const r = await run({ headers: { authorization: `Bearer ${t}` }, body: { action: 'unlock' } });
    expect(r.next).toBe(true);
  });

  it('401 when JWT user does not exist', async () => {
    User.findById.mockResolvedValue(null);
    const t = jwt.sign({ id: 'gone' }, 'test-secret');
    expect((await run({ headers: { authorization: `Bearer ${t}` } })).status).toBe(401);
  });

  it('accepts hub token for camera_start', async () => {
    mockDevice({ api_token: HUB_TOKEN, type: 'hub' });
    const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { device_id: 'hb_001', action: 'camera_start' } });
    expect(r.next).toBe(true);
  });

  it.each(['reboot', 'system_restart', 'amp_play', 'camera_restart'])(
    'hub token cannot send %s (403)', async (action) => {
      mockDevice({ api_token: HUB_TOKEN, type: 'hub' });
      const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { device_id: 'hb_001', action } });
      expect(r.status).toBe(403);
    });

  it.each(['lock', 'unlock'])('hub token can %s the door lock (actuator)', async (action) => {
    mockDevice({ api_token: HUB_TOKEN, type: 'hub' });
    const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { device_id: 'hb_001', action } }, 'dl_001');
    expect(r.next).toBe(true);
  });

  it.each(['lock', 'unlock'])('hub token cannot %s a non-lock device (403)', async (action) => {
    mockDevice({ api_token: HUB_TOKEN, type: 'hub' });
    const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { device_id: 'hb_001', action } }, 'ss_001');
    expect(r.status).toBe(403);
  });

  it('non-hub device token is 403', async () => {
    mockDevice({ api_token: HUB_TOKEN, type: 'doorbell' });
    const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { device_id: 'db_001', action: 'camera_start' } });
    expect(r.status).toBe(403);
  });

  it('wrong device token is 403', async () => {
    mockDevice({ api_token: 'b'.repeat(64), type: 'hub' });
    const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { device_id: 'hb_001', action: 'camera_start' } });
    expect(r.status).toBe(403);
  });

  it('device token without body.device_id is 401', async () => {
    const r = await run({ headers: { authorization: `Bearer ${HUB_TOKEN}` }, body: { action: 'camera_start' } });
    expect(r.status).toBe(401);
  });
});
