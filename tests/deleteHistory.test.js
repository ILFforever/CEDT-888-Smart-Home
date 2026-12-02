const request = require('supertest');

// Log every request in as a user whose role the test controls; authorize()
// behaves like the real one (403 unless the role is allowed).
let mockRole = 'admin';
jest.mock('../middleware/auth', () => {
  const protect = (req, res, next) => { req.user = { id: 'u1', role: mockRole }; next(); };
  return {
    protect,
    protectUserOrDevice: protect,
    authorize: (...roles) => (req, res, next) =>
      roles.includes(req.user.role)
        ? next()
        : res.status(403).json({ success: false, message: 'User role is not authorized to access this route' }),
  };
});
jest.mock('../config/firebase');
jest.mock('../config/mqtt');

const { getFirestore, admin } = require('../config/firebase');
const app = require('../server');

const BUCKET = 'test-bucket';

// Firestore stub: devices/<device>/<collection>/<id> resolves to `docRef`
function mockFirestore(docRef) {
  const collectionRef = { doc: jest.fn().mockReturnValue(docRef) };
  const deviceRef = { collection: jest.fn().mockReturnValue(collectionRef) };
  const db = {
    collection: jest.fn().mockReturnValue({ doc: jest.fn().mockReturnValue(deviceRef) }),
  };
  getFirestore.mockReturnValue(db);
  return { db, deviceRef, collectionRef };
}

describe('Delete face detections and device logs', () => {
  let fileDelete;
  let bucketFile;

  beforeEach(() => {
    jest.clearAllMocks();
    mockRole = 'admin';
    fileDelete = jest.fn().mockResolvedValue();
    bucketFile = jest.fn().mockReturnValue({ delete: fileDelete });
    admin.storage = jest.fn(() => ({ bucket: () => ({ name: BUCKET, file: bucketFile }) }));
  });

  describe('admin only', () => {
    it('refuses a non-admin user for both routes and deletes nothing', async () => {
      mockRole = 'user';
      const docRef = { get: jest.fn(), delete: jest.fn() };
      mockFirestore(docRef);

      await request(app).delete('/api/v1/devices/db_001/face-detections/ev1').expect(403);
      await request(app).delete('/api/v1/devices/db_001/logs/log1').expect(403);

      expect(docRef.get).not.toHaveBeenCalled();
      expect(docRef.delete).not.toHaveBeenCalled();
      expect(bucketFile).not.toHaveBeenCalled();
    });
  });

  describe('DELETE /api/v1/devices/:device_id/face-detections/:event_id', () => {
    it('deletes the detection and its snapshot image', async () => {
      const docRef = {
        get: jest.fn().mockResolvedValue({
          exists: true,
          data: () => ({ image: `https://storage.googleapis.com/${BUCKET}/face_detections/db_001/123.jpg` }),
        }),
        delete: jest.fn().mockResolvedValue(),
      };
      const { deviceRef, collectionRef } = mockFirestore(docRef);

      const res = await request(app).delete('/api/v1/devices/db_001/face-detections/ev1').expect(200);

      expect(deviceRef.collection).toHaveBeenCalledWith('face_detections');
      expect(collectionRef.doc).toHaveBeenCalledWith('ev1');
      expect(bucketFile).toHaveBeenCalledWith('face_detections/db_001/123.jpg');
      expect(fileDelete).toHaveBeenCalledWith({ ignoreNotFound: true });
      expect(docRef.delete).toHaveBeenCalled();
      expect(res.body).toMatchObject({ status: 'ok', image_deleted: true });
    });

    it('never deletes a storage object outside this device\'s folder', async () => {
      const docRef = {
        get: jest.fn().mockResolvedValue({
          exists: true,
          data: () => ({ image: `https://storage.googleapis.com/${BUCKET}/face_detections/other_device/1.jpg` }),
        }),
        delete: jest.fn().mockResolvedValue(),
      };
      mockFirestore(docRef);

      const res = await request(app).delete('/api/v1/devices/db_001/face-detections/ev1').expect(200);

      expect(bucketFile).not.toHaveBeenCalled();
      expect(docRef.delete).toHaveBeenCalled();
      expect(res.body.image_deleted).toBe(false);
    });

    it('still deletes the entry when the image delete fails', async () => {
      fileDelete.mockRejectedValue(new Error('storage down'));
      const docRef = {
        get: jest.fn().mockResolvedValue({
          exists: true,
          data: () => ({ image: `https://storage.googleapis.com/${BUCKET}/face_detections/db_001/9.jpg` }),
        }),
        delete: jest.fn().mockResolvedValue(),
      };
      mockFirestore(docRef);

      const res = await request(app).delete('/api/v1/devices/db_001/face-detections/ev1').expect(200);

      expect(docRef.delete).toHaveBeenCalled();
      expect(res.body.image_deleted).toBe(false);
    });

    it('returns 404 for an unknown detection', async () => {
      const docRef = { get: jest.fn().mockResolvedValue({ exists: false }), delete: jest.fn() };
      mockFirestore(docRef);

      await request(app).delete('/api/v1/devices/db_001/face-detections/nope').expect(404);
      expect(docRef.delete).not.toHaveBeenCalled();
    });
  });

  describe('DELETE /api/v1/devices/:device_id/logs/:log_id', () => {
    it('deletes the log entry', async () => {
      const docRef = { get: jest.fn().mockResolvedValue({ exists: true, data: () => ({}) }), delete: jest.fn().mockResolvedValue() };
      const { deviceRef, collectionRef } = mockFirestore(docRef);

      const res = await request(app).delete('/api/v1/devices/db_001/logs/log1').expect(200);

      expect(deviceRef.collection).toHaveBeenCalledWith('device_logs');
      expect(collectionRef.doc).toHaveBeenCalledWith('log1');
      expect(docRef.delete).toHaveBeenCalled();
      expect(res.body).toMatchObject({ status: 'ok', log_id: 'log1' });
    });

    it('returns 404 for an unknown log entry', async () => {
      const docRef = { get: jest.fn().mockResolvedValue({ exists: false }), delete: jest.fn() };
      mockFirestore(docRef);

      await request(app).delete('/api/v1/devices/db_001/logs/nope').expect(404);
      expect(docRef.delete).not.toHaveBeenCalled();
    });
  });
});
