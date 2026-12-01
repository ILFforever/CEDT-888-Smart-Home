const express = require('express');
const { getVoiceClip } = require('../controllers/voice');

const router = express.Router();

// @route   GET /api/v1/voice/:id.mp3
// @desc    Voice broadcast clip, downloaded by the hub's amplifier (plain HTTP)
// @access  Public (unguessable id, expires after 10 minutes)
router.get('/:id', getVoiceClip);

module.exports = router;
