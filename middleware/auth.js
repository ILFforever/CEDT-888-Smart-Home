const jwt = require('jsonwebtoken');
const User = require('../models/User');
const { authenticateDevice } = require('./deviceAuth');
const { getFirestore } = require('../config/firebase');

// Protect routes
exports.protect = async (req, res, next) => {
    let token;

    if (req.headers.authorization && req.headers.authorization.startsWith('Bearer')) {
        token = req.headers.authorization.split(' ')[1];
    } else if (req.cookies.token) {
        token = req.cookies.token;
    }

    if (!token) {
        return res.status(401).json({ success: false, message: 'Not authorized to access this route' });
    }

    try {
        const decoded = jwt.verify(token, process.env.JWT_SECRET);

        // Find user by ID
        req.user = await User.findById(decoded.id);
        if (!req.user) {
            return res.status(401).json({ success: false, message: 'User not found' });
        }

        next();
    } catch (err) {
        console.log(err.stack);
        return res.status(401).json({ success: false, message: 'Not authorized to access this route' });
    }
};

// Grant access to specific roles
exports.authorize = (...roles) => {
    return (req, res, next) => {
        // Check if user exists and has required role
        if (!req.user || !roles.includes(req.user.role)) {
            return res.status(403).json({
                success: false,
                message: 'User role is not authorized to access this route'
            });
        }

        next();
    };
};

// Actions a Hub device token may queue for another device via POST /:device_id/command.
// Deliberately limited to live camera/mic control; lock/unlock/reboot etc. stay user-only.
const HUB_ALLOWED_COMMAND_ACTIONS = ['camera_start', 'camera_stop', 'mic_start', 'mic_stop'];
exports.HUB_ALLOWED_COMMAND_ACTIONS = HUB_ALLOWED_COMMAND_ACTIONS;

// Door lock actions a Hub may send, only to a door lock (device type 'actuator').
// Trade-off accepted by the owner: the Hub token is sent over plain HTTP, so a sniffed token
// could also lock/unlock the door.
const HUB_DOOR_LOCK_ACTIONS = ['lock', 'unlock'];
exports.HUB_DOOR_LOCK_ACTIONS = HUB_DOOR_LOCK_ACTIONS;

// Accept either a user JWT (full access, same as `protect`) or a Hub device token
// (restricted to HUB_ALLOWED_COMMAND_ACTIONS). The device caller identifies itself
// with body.device_id (e.g. "hb_001"); the route :device_id is the command TARGET.
exports.protectUserOrDevice = async (req, res, next) => {
    const header = req.headers.authorization;
    const bearer = header && header.startsWith('Bearer ') ? header.split(' ')[1] : null;
    const token = bearer || (req.cookies && req.cookies.token);

    if (!token) {
        return res.status(401).json({ success: false, message: 'Not authorized to access this route' });
    }

    // 1) Try as a user JWT
    let decoded = null;
    try {
        decoded = jwt.verify(token, process.env.JWT_SECRET);
    } catch (err) {
        decoded = null;
    }

    if (decoded) {
        try {
            req.user = await User.findById(decoded.id);
        } catch (err) {
            return res.status(401).json({ success: false, message: 'Not authorized to access this route' });
        }
        if (!req.user) {
            return res.status(401).json({ success: false, message: 'User not found' });
        }
        return next();
    }

    // 2) Fall back to a device token (header only)
    if (!bearer || !req.body || !req.body.device_id) {
        return res.status(401).json({ success: false, message: 'Not authorized to access this route' });
    }

    return authenticateDevice(req, res, () => {
        if (!req.device || req.device.type !== 'hub') {
            return res.status(403).json({ success: false, message: 'Only hub devices may use device auth on this route' });
        }
        const action = req.body && req.body.action;
        if (HUB_ALLOWED_COMMAND_ACTIONS.includes(action)) {
            return next();
        }
        if (HUB_DOOR_LOCK_ACTIONS.includes(action)) {
            // only towards a door lock
            return getFirestore().collection('devices').doc(req.params.device_id).get()
                .then((doc) => {
                    if (!doc.exists || doc.data().type !== 'actuator') {
                        return res.status(403).json({ success: false, message: 'Hub lock/unlock is only allowed for a door lock' });
                    }
                    next();
                })
                .catch(() => res.status(500).json({ success: false, message: 'Authentication error' }));
        }
        return res.status(403).json({
            success: false,
            message: `Hub devices may only send: ${HUB_ALLOWED_COMMAND_ACTIONS.concat(HUB_DOOR_LOCK_ACTIONS).join(', ')}`
        });
    });
};
