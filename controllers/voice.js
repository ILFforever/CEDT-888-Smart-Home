/**
 * Voice broadcast: a resident records a short message in the dashboard and it
 * plays on the hub's speaker.
 *
 * Flow: browser recording (webm/opus or mp4/aac) -> POST here -> ffmpeg turns
 * it into MP3 -> kept in memory under a random id -> the hub is told to play
 * http://<host>/api/v1/voice/<id>.mp3 (amp_play, the same path radio uses).
 * The amplifier cannot do TLS, so the clip URL is plain HTTP; the id is 128
 * random bits and the clip expires after CLIP_TTL_MS.
 */
const crypto = require('crypto');
const fs = require('fs/promises');
const os = require('os');
const path = require('path');
const { spawn } = require('child_process');

const CLIP_TTL_MS = 10 * 60 * 1000; // clip is downloadable for 10 minutes
const MAX_SECONDS = 60; // longer recordings are cut
const MAX_CLIPS = 20; // oldest clips are dropped beyond this

const clips = new Map(); // id -> { mp3: Buffer, expires: number }

function pruneClips() {
  const now = Date.now();
  for (const [id, clip] of clips) {
    if (clip.expires <= now) clips.delete(id);
  }
  while (clips.size > MAX_CLIPS) {
    clips.delete(clips.keys().next().value);
  }
}

/** Convert any browser recording to mono MP3 the ESP32 decoder plays well. */
async function toMp3(inputBuffer) {
  // Written to a file first: Safari's mp4 recordings keep their index at the
  // end, which ffmpeg cannot read from a pipe.
  const inFile = path.join(os.tmpdir(), `voice-${crypto.randomBytes(8).toString('hex')}`);
  await fs.writeFile(inFile, inputBuffer);
  try {
    return await new Promise((resolve, reject) => {
      const ff = spawn('ffmpeg', [
        '-hide_banner', '-loglevel', 'error',
        '-i', inFile,
        '-t', String(MAX_SECONDS),
        '-vn',
        // 0.4 s of lead-in so the amplifier's buffering does not clip the first word
        '-af', 'adelay=400:all=1,loudnorm=I=-16:TP=-1.5',
        '-ac', '1', '-ar', '44100', '-b:a', '96k',
        '-f', 'mp3', 'pipe:1',
      ]);
      const out = [];
      let err = '';
      ff.stdout.on('data', (d) => out.push(d));
      ff.stderr.on('data', (d) => { err += d; });
      ff.on('error', (e) => reject(new Error(`ffmpeg not available: ${e.message}`)));
      ff.on('close', (code) => {
        const mp3 = Buffer.concat(out);
        if (code === 0 && mp3.length > 0) resolve(mp3);
        else reject(new Error(`ffmpeg failed (${code}): ${err.slice(0, 300)}`));
      });
    });
  } finally {
    fs.unlink(inFile).catch(() => {});
  }
}

/**
 * @route   POST /api/v1/devices/:device_id/voice
 * @desc    Upload a recorded message (multipart field "audio") and play it on the hub
 * @access  Private (user token)
 */
const createVoiceBroadcast = (queueCommand) => async (req, res) => {
  try {
    const { device_id } = req.params;
    if (!/^hb_[A-Za-z0-9_-]+$/.test(device_id)) {
      return res.status(400).json({ status: 'error', message: 'Voice broadcast only works on a hub (hb_*)' });
    }
    if (!req.file || !req.file.buffer || req.file.buffer.length === 0) {
      return res.status(400).json({ status: 'error', message: 'No recording received (field "audio")' });
    }

    const mp3 = await toMp3(req.file.buffer);

    pruneClips();
    const id = crypto.randomBytes(16).toString('hex');
    clips.set(id, { mp3, expires: Date.now() + CLIP_TTL_MS });

    // Plain HTTP on purpose (the amplifier has no TLS). VOICE_BASE_URL
    // overrides the host if the backend is reached through another name.
    const base = (process.env.VOICE_BASE_URL || `http://${req.get('host')}`).replace(/\/+$/, '');
    const url = `${base}/api/v1/voice/${id}.mp3`;

    const queued = await queueCommand(device_id, 'amp_play', { url });
    if (!queued.success) {
      clips.delete(id);
      return res.status(502).json({ status: 'error', message: 'Could not reach the hub' });
    }

    console.log(`[Voice] ${device_id} - broadcast queued (${(mp3.length / 1024).toFixed(1)} KB mp3)`);
    res.json({ status: 'ok', command_id: queued.commandId, bytes: mp3.length, expires_in_s: CLIP_TTL_MS / 1000 });
  } catch (error) {
    console.error('[Voice] Error:', error.message);
    res.status(500).json({ status: 'error', message: 'Could not prepare the recording' });
  }
};

/**
 * @route   GET /api/v1/voice/:id.mp3
 * @desc    The clip itself, fetched by the hub's amplifier
 * @access  Public, but only with the unguessable id and before it expires
 */
const getVoiceClip = (req, res) => {
  const id = String(req.params.id || '').replace(/\.mp3$/, '');
  const clip = /^[a-f0-9]{32}$/.test(id) ? clips.get(id) : null;
  if (!clip || clip.expires <= Date.now()) {
    return res.status(404).send('Not found');
  }
  res.set({
    'Content-Type': 'audio/mpeg',
    'Content-Length': clip.mp3.length,
    'Cache-Control': 'no-store',
  });
  res.end(clip.mp3);
};

module.exports = { createVoiceBroadcast, getVoiceClip };
