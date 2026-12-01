'use client';

import React, { useEffect, useRef, useState } from 'react';
import { Megaphone, Square, X } from 'lucide-react';
import { notify } from '@/components/glass/GlassRuntime';
import { sendVoiceBroadcast } from '@/services/devices.service';

/**
 * Voice broadcast: record a short message with this computer's microphone and
 * play it on the hub speaker. Recording happens in the browser; the backend
 * converts it to MP3 and tells the hub to play it.
 */

const MAX_SECONDS = 30;
const MIN_MS = 600;

type Phase = 'idle' | 'starting' | 'recording' | 'sending';

function pickMimeType(): string {
  const options = ['audio/webm;codecs=opus', 'audio/ogg;codecs=opus', 'audio/mp4', 'audio/webm'];
  if (typeof MediaRecorder === 'undefined') return '';
  return options.find(t => MediaRecorder.isTypeSupported(t)) ?? '';
}

function micErrorMessage(error: unknown): string {
  const name = (error as { name?: string })?.name;
  if (name === 'NotAllowedError' || name === 'SecurityError') {
    return 'Microphone access is blocked. Allow it in your browser to send a message.';
  }
  if (name === 'NotFoundError') return 'No microphone was found on this computer.';
  return 'The microphone could not be started.';
}

export default function VoiceBroadcastCard({
  deviceId,
  online,
  iconStyle,
}: {
  deviceId: string | undefined;
  online: boolean;
  iconStyle?: React.CSSProperties;
}) {
  const [phase, setPhase] = useState<Phase>('idle');
  const [elapsed, setElapsed] = useState(0);

  const recorderRef = useRef<MediaRecorder | null>(null);
  const streamRef = useRef<MediaStream | null>(null);
  const chunksRef = useRef<Blob[]>([]);
  const startedAtRef = useRef(0);
  const timerRef = useRef<ReturnType<typeof setInterval> | null>(null);
  const sendOnStopRef = useRef(true);

  const supported =
    typeof window !== 'undefined' && !!navigator.mediaDevices?.getUserMedia && typeof MediaRecorder !== 'undefined';

  const releaseMic = () => {
    if (timerRef.current) clearInterval(timerRef.current);
    timerRef.current = null;
    streamRef.current?.getTracks().forEach(t => t.stop());
    streamRef.current = null;
  };

  useEffect(() => () => {
    sendOnStopRef.current = false;
    if (recorderRef.current?.state === 'recording') recorderRef.current.stop();
    releaseMic();
  }, []);

  const send = async (recording: Blob) => {
    if (!deviceId) return;
    setPhase('sending');
    try {
      await sendVoiceBroadcast(deviceId, recording);
      void notify('Your message is playing on the hub speaker.');
    } catch {
      void notify('The message could not be sent to the hub. Please try again.');
    } finally {
      setPhase('idle');
    }
  };

  const start = async () => {
    if (!deviceId || phase !== 'idle') return;
    setPhase('starting');
    try {
      const stream = await navigator.mediaDevices.getUserMedia({
        audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true },
      });
      streamRef.current = stream;
      const mimeType = pickMimeType();
      const recorder = new MediaRecorder(stream, mimeType ? { mimeType } : undefined);
      recorderRef.current = recorder;
      chunksRef.current = [];
      sendOnStopRef.current = true;

      recorder.ondataavailable = e => {
        if (e.data.size > 0) chunksRef.current.push(e.data);
      };
      recorder.onstop = () => {
        const duration = Date.now() - startedAtRef.current;
        releaseMic();
        const recording = new Blob(chunksRef.current, { type: recorder.mimeType || mimeType || 'audio/webm' });
        if (!sendOnStopRef.current) {
          setPhase('idle');
        } else if (duration < MIN_MS || recording.size === 0) {
          setPhase('idle');
          void notify('That was too short to send. Hold on a moment longer before stopping.');
        } else {
          void send(recording);
        }
      };

      startedAtRef.current = Date.now();
      setElapsed(0);
      recorder.start();
      setPhase('recording');
      timerRef.current = setInterval(() => {
        const s = Math.floor((Date.now() - startedAtRef.current) / 1000);
        setElapsed(s);
        if (s >= MAX_SECONDS && recorder.state === 'recording') recorder.stop();
      }, 250);
    } catch (error) {
      releaseMic();
      setPhase('idle');
      void notify(micErrorMessage(error));
    }
  };

  const stop = (sendIt: boolean) => {
    sendOnStopRef.current = sendIt;
    if (recorderRef.current?.state === 'recording') recorderRef.current.stop();
  };

  const recording = phase === 'recording';
  const disabled = !online || !deviceId || !supported;

  let status = 'Record a message from this computer';
  let detail = `Plays on the hub speaker. Up to ${MAX_SECONDS} seconds.`;
  if (!supported) {
    status = 'Not available in this browser';
    detail = 'This browser cannot record audio here.';
  } else if (!online) {
    detail = 'The hub is offline.';
  } else if (phase === 'starting') {
    status = 'Starting the microphone';
  } else if (recording) {
    status = `Recording ${elapsed}s`;
    detail = 'Press Send when you are done.';
  } else if (phase === 'sending') {
    status = 'Sending to the hub';
    detail = 'It will start playing in a few seconds.';
  }

  return (
    <section className="g-pane g-card hub-a-mic">
      <header>
        <h2>Voice broadcast</h2>
        <span className="g-label">{recording ? 'recording' : 'speaker'}</span>
      </header>
      <div className="g-row g-row--between">
        <div className="g-row">
          <span style={iconStyle}>
            <Megaphone size={22} strokeWidth={1.8} />
          </span>
          <div>
            <div role="status" aria-live="polite">{status}</div>
            <p className="g-sub" style={{ margin: 0 }}>{detail}</p>
          </div>
        </div>
        {recording ? (
          <div className="g-row">
            <button className="g-btn g-btn--ghost" type="button" onClick={() => stop(false)} aria-label="Cancel recording">
              <X size={16} /> Cancel
            </button>
            <button className="g-btn g-btn--primary" type="button" onClick={() => stop(true)}>
              <Square size={14} /> Send
            </button>
          </div>
        ) : (
          <button
            className="g-btn g-btn--primary"
            type="button"
            onClick={start}
            disabled={disabled || phase !== 'idle'}
          >
            <Megaphone size={16} /> {phase === 'sending' ? 'Sending' : 'Record'}
          </button>
        )}
      </div>
    </section>
  );
}
