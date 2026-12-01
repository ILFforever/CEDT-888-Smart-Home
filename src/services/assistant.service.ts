import { getCookie } from '@/utils/cookies';
import type { ChatErrorCode, ChatStreamEvent, ChatTurn } from '@/lib/assistant/types';

/**
 * Talks to our own /api/chat route (same origin), never to the LLM gateway:
 * the gateway key stays on the server. The route answers with
 * newline-delimited JSON events, handed to `onEvent` as they arrive.
 */
export async function streamChat(
  messages: ChatTurn[],
  onEvent: (e: ChatStreamEvent) => void,
  signal: AbortSignal,
): Promise<void> {
  const token = getCookie('auth_token');
  let res: Response;
  try {
    res = await fetch('/api/chat', {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        ...(token ? { Authorization: `Bearer ${token}` } : {}),
      },
      body: JSON.stringify({ messages }),
      signal,
    });
  } catch (e) {
    if (signal.aborted) throw e;
    onEvent({ t: 'error', code: 'upstream', message: 'Could not reach the assistant. Check your connection and try again.' });
    return;
  }

  if (!res.ok || !res.body) {
    let code: ChatErrorCode = 'upstream';
    let message = 'The assistant is not responding right now. Try again in a moment.';
    try {
      const j = await res.json();
      if (j?.error?.message) message = j.error.message;
      if (j?.error?.code) code = j.error.code;
    } catch {
      /* not JSON */
    }
    onEvent({ t: 'error', code, message });
    return;
  }

  const reader = res.body.getReader();
  const dec = new TextDecoder();
  let buf = '';
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    buf += dec.decode(value, { stream: true });
    let nl: number;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const line = buf.slice(0, nl).trim();
      buf = buf.slice(nl + 1);
      if (!line) continue;
      try {
        onEvent(JSON.parse(line) as ChatStreamEvent);
      } catch {
        /* skip a malformed line */
      }
    }
  }
}
