/**
 * Read-only access to the Express backend, on behalf of the signed-in
 * resident. Every request carries *their* JWT, so the backend's own
 * `protect` / `authorize('admin')` checks decide what the assistant may see —
 * a resident's question can never reach data their account cannot.
 *
 * Only GET is exposed here. The assistant has no path to a write.
 */

const API_ROOT = (
  process.env.BACKEND_API_URL ||
  process.env.NEXT_PUBLIC_API_URL ||
  'http://localhost:5000'
).replace(/\/+$/, '') + '/api/v1';

export class BackendError extends Error {
  constructor(public status: number, message: string) {
    super(message);
  }
}

export async function backendGet<T = any>(
  path: string,
  token: string,
  { timeoutMs = 8000, signal }: { timeoutMs?: number; signal?: AbortSignal } = {},
): Promise<T> {
  const timeout = AbortSignal.timeout(timeoutMs);
  const res = await fetch(API_ROOT + path, {
    method: 'GET',
    headers: { Authorization: `Bearer ${token}`, Accept: 'application/json' },
    signal: signal ? AbortSignal.any([signal, timeout]) : timeout,
    cache: 'no-store',
  });
  let body: any = null;
  try {
    body = await res.json();
  } catch {
    /* Express answers unknown routes with an HTML page. */
  }
  if (!res.ok) {
    throw new BackendError(res.status, body?.message || `Request failed (${res.status})`);
  }
  return body as T;
}

export interface SignedInUser {
  id: string;
  name: string;
  role: 'user' | 'admin';
}

/** Checks the token with the backend and returns who it belongs to. */
export async function verifyUser(token: string): Promise<SignedInUser | null> {
  try {
    const res = await backendGet<{ success: boolean; data?: any }>('/auth/curuser', token, { timeoutMs: 8000 });
    if (!res?.success || !res.data) return null;
    return {
      id: String(res.data.id ?? ''),
      name: String(res.data.name ?? ''),
      role: res.data.role === 'admin' ? 'admin' : 'user',
    };
  } catch (e) {
    if (e instanceof BackendError && (e.status === 401 || e.status === 403)) return null;
    throw e;
  }
}

/* ---------- time ---------- */

export const HOME_TZ = 'Asia/Bangkok';

/** Accepts an ISO string, epoch ms, or a Firestore {_seconds} object. */
export function toDate(value: unknown): Date | null {
  if (value == null) return null;
  if (typeof value === 'object' && value !== null && '_seconds' in value) {
    const s = Number((value as { _seconds: unknown })._seconds);
    return Number.isFinite(s) ? new Date(s * 1000) : null;
  }
  if (typeof value === 'string' || typeof value === 'number') {
    const d = new Date(value);
    return Number.isNaN(d.getTime()) ? null : d;
  }
  return null;
}

const clock = new Intl.DateTimeFormat('en-GB', {
  timeZone: HOME_TZ,
  weekday: 'short',
  day: 'numeric',
  month: 'short',
  hour: '2-digit',
  minute: '2-digit',
  hour12: false,
});

function ago(ms: number): string {
  const m = Math.round(ms / 60000);
  if (m < 1) return 'just now';
  if (m < 60) return `${m} min ago`;
  const h = Math.round(m / 60);
  if (h < 48) return `${h} h ago`;
  return `${Math.round(h / 24)} days ago`;
}

/** "Tue 1 Dec, 11:42 (5 min ago)" in the home's time zone. */
export function when(value: unknown, now = Date.now()): string | null {
  const d = toDate(value);
  if (!d) return null;
  return `${clock.format(d)} (${ago(now - d.getTime())})`;
}

export function nowInHome(): string {
  return new Intl.DateTimeFormat('en-GB', {
    timeZone: HOME_TZ,
    dateStyle: 'full',
    timeStyle: 'short',
  }).format(new Date());
}
