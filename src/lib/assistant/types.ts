/**
 * Types shared by the chat route (server) and the chat widget (browser).
 *
 * The assistant can READ the house through tools, but it never changes
 * anything. When a resident asks it to do something — lock a door, stop the
 * music — it can only *suggest* one of the actions below. The route sends that
 * suggestion to the browser as an action card, and the widget runs it with the
 * same service calls the dashboard buttons use, and only when the resident
 * presses the card's button. No route on the server executes an action.
 */

export type AssistantAction =
  | { kind: 'lock_door'; deviceId: string; label: string; state?: LockState }
  | { kind: 'unlock_door'; deviceId: string; label: string; state?: LockState }
  /** `count` is how many locks still need to change, not how many exist. */
  | { kind: 'lock_all_doors'; count: number }
  | { kind: 'unlock_all_doors'; count: number }
  | { kind: 'mark_alerts_read'; alertIds: string[] }
  | { kind: 'stop_music' }
  | { kind: 'set_volume'; level: number };

export type AssistantActionKind = AssistantAction['kind'];

/** A lock's state as read from the backend when the card was made. */
export type LockState = 'locked' | 'unlocked' | 'unknown';

/** A suggestion as it reaches the browser, with an id for the card's state. */
export type ActionProposal = AssistantAction & { id: string };

/** One message of conversation history, as the widget sends it. */
export interface ChatTurn {
  role: 'user' | 'assistant';
  content: string;
  /** When the message was written (epoch ms), so old answers can be marked as old. */
  at?: number;
}

/** Newline-delimited JSON events streamed from /api/chat. */
export type ChatStreamEvent =
  | { t: 'status'; text: string }
  | { t: 'text'; d: string }
  /** Drop the text streamed so far in this reply (it preceded a tool call). */
  | { t: 'reset' }
  | { t: 'action'; action: ActionProposal }
  | { t: 'error'; code: ChatErrorCode; message: string }
  | { t: 'done' };

export type ChatErrorCode =
  | 'unauthorized'
  | 'bad_request'
  | 'rate_limited'
  | 'budget'
  | 'not_configured'
  | 'upstream'
  | 'empty';

/** Volume range of the amplifiers, matching the broadcast slider. */
export const VOLUME_MAX = 21;

/** Limits the route enforces on what the browser sends. */
export const CHAT_LIMITS = {
  /** Turns of history sent to the model; older ones are dropped. */
  maxTurns: 12,
  /** Characters per message. */
  maxChars: 4000,
} as const;
