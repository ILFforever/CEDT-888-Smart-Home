import {
  findDoorbellDevice,
  findHubDevice,
  getAllDevices,
  getLockStatus,
  lockAllDoors,
  markMultipleAlertsAsRead,
  sendCommand,
  unlockAllDoors,
} from '@/services/devices.service';
import { VOLUME_MAX, type AssistantAction } from '@/lib/assistant/types';

/**
 * Runs an action card — in the browser, with the resident's own session, and
 * only from the card's button. These are the same service calls the dashboard
 * controls make; nothing here is reachable by the model.
 */

export interface ActionCopy {
  title: string;
  note?: string;
  button: string;
  running: string;
  done: string;
}

export function actionCopy(a: AssistantAction): ActionCopy {
  switch (a.kind) {
    case 'lock_door':
      return {
        title: `Lock ${a.label}`,
        note: a.state === 'unlocked' ? 'It is unlocked right now.' : a.state === 'unknown' ? 'The lock did not report its state.' : undefined,
        button: 'Lock',
        running: 'Locking…',
        done: `${a.label} is locked.`,
      };
    case 'unlock_door':
      return {
        title: `Unlock ${a.label}`,
        note: `${a.state === 'locked' ? 'It is locked right now. ' : ''}Anyone at the door will be able to open it.`,
        button: 'Unlock',
        running: 'Unlocking…',
        done: `${a.label} is unlocked.`,
      };
    case 'lock_all_doors':
      return {
        title: a.count === 1 ? 'Lock the open door' : `Lock ${a.count} open doors`,
        button: 'Lock all',
        running: 'Locking…',
        done: 'Lock command sent to every door.',
      };
    case 'unlock_all_doors':
      return {
        title: a.count === 1 ? 'Unlock the locked door' : `Unlock ${a.count} locked doors`,
        note: 'Anyone at a door will be able to open it.',
        button: 'Unlock all',
        running: 'Unlocking…',
        done: 'Unlock command sent to every door.',
      };
    case 'mark_alerts_read':
      return {
        title: `Mark ${a.alertIds.length} alert${a.alertIds.length === 1 ? '' : 's'} as read`,
        button: 'Mark as read',
        running: 'Updating…',
        done: 'Alerts marked as read.',
      };
    case 'stop_music':
      return { title: 'Stop the music', note: 'Hub and doorbell speakers.', button: 'Stop', running: 'Stopping…', done: 'Music stopped.' };
    case 'set_volume':
      return {
        title: `Set speaker volume to ${a.level} of ${VOLUME_MAX}`,
        note: 'Hub and doorbell speakers.',
        button: 'Set volume',
        running: 'Setting…',
        done: `Volume set to ${a.level}.`,
      };
  }
}

/** The same wait DoorCard does: send, then watch the lock until it reports the new state. */
async function moveLock(deviceId: string, action: 'lock' | 'unlock'): Promise<void> {
  if (!deviceId.startsWith('dl_')) throw new Error('Not a door lock');
  const result = await sendCommand(deviceId, action, { timeout: 5000 });
  if (!result || result.status !== 'ok') throw new Error('The lock did not accept the command.');
  const want = action === 'lock' ? 'locked' : 'unlocked';
  const started = Date.now();
  while (Date.now() - started < 20000) {
    const s = await getLockStatus(deviceId).catch(() => null);
    if (s?.lock_state === want) return;
    await new Promise(r => setTimeout(r, 1000));
  }
  throw new Error(`The command was sent, but the lock has not confirmed it is ${want}. Check the door on the Home page.`);
}

/* The broadcast card keeps its slider in localStorage and listens for this
   event, so a volume change from the chat shows up there too. */
const VOLUME_STORAGE_KEY = 'arduino888.broadcast.volume';
const VOLUME_CHANGE_EVENT = 'arduino888:broadcast-volume-change';

async function speakers() {
  const { devices } = await getAllDevices();
  const list = [findHubDevice(devices), findDoorbellDevice(devices)].filter(
    (d): d is NonNullable<typeof d> => !!d,
  );
  if (!list.length) throw new Error('No speakers found.');
  return list;
}

export async function runAction(a: AssistantAction): Promise<void> {
  switch (a.kind) {
    case 'lock_door':
      return moveLock(a.deviceId, 'lock');
    case 'unlock_door':
      return moveLock(a.deviceId, 'unlock');
    case 'lock_all_doors': {
      const r = await lockAllDoors();
      if (!r.success) throw new Error('Some doors did not lock. Check each lock on the Home page.');
      return;
    }
    case 'unlock_all_doors': {
      const r = await unlockAllDoors();
      if (!r.success) throw new Error('Some doors did not unlock. Check each lock on the Home page.');
      return;
    }
    case 'mark_alerts_read': {
      /* The backend writes them in one Firestore batch, which holds at most
         500 writes, so send them in smaller groups. */
      for (let i = 0; i < a.alertIds.length; i += 400) {
        const ok = await markMultipleAlertsAsRead(a.alertIds.slice(i, i + 400));
        if (!ok) throw new Error(i ? 'Only some of the alerts were marked as read. Try again.' : 'The alerts could not be updated.');
      }
      return;
    }
    case 'stop_music': {
      const list = await speakers();
      const r = await Promise.allSettled(list.map(d => sendCommand(d.device_id, 'amp_stop')));
      if (r.every(x => x.status === 'rejected')) throw new Error('The speakers did not respond.');
      return;
    }
    case 'set_volume': {
      const level = Math.max(0, Math.min(VOLUME_MAX, Math.round(a.level)));
      const list = await speakers();
      const r = await Promise.allSettled(list.map(d => sendCommand(d.device_id, 'amp_volume', { level })));
      if (r.every(x => x.status === 'rejected')) throw new Error('The speakers did not respond.');
      try {
        window.localStorage.setItem(VOLUME_STORAGE_KEY, String(level));
      } catch {
        /* storage blocked */
      }
      window.dispatchEvent(new CustomEvent<number>(VOLUME_CHANGE_EVENT, { detail: level }));
      return;
    }
  }
}
