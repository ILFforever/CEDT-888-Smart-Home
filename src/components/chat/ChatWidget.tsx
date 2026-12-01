'use client';

import React, { useCallback, useEffect, useId, useRef, useState } from 'react';
import { usePathname } from 'next/navigation';
import {
  ArrowUp,
  CheckCheck,
  Lock,
  MessageCircle,
  RotateCcw,
  Square,
  Unlock,
  Volume2,
  VolumeX,
  X,
} from 'lucide-react';
import { useAuth } from '@/context/AuthContext';
import { streamChat } from '@/services/assistant.service';
import type { ActionProposal, ChatTurn } from '@/lib/assistant/types';
import { CHAT_LIMITS } from '@/lib/assistant/types';
import { ChatMarkdown } from './ChatMarkdown';
import { actionCopy, runAction } from './chatActions';

/**
 * The home assistant: a launcher in the bottom-right corner that opens a
 * chat panel on every signed-in page.
 *
 * Answers come from /api/chat, which looks things up with the resident's own
 * session. When it suggests doing something, it arrives here as an action
 * card, and the card's button is the only way that action runs.
 */

type CardState =
  | { s: 'idle' }
  | { s: 'running' }
  | { s: 'done' }
  | { s: 'failed'; message: string }
  | { s: 'dismissed' }
  | { s: 'expired' };

interface Message {
  id: string;
  role: 'user' | 'assistant';
  text: string;
  actions: ActionProposal[];
  error?: string;
  at: number;
}

/* A suggested unlock should not sit on screen as a live button forever. */
const CARD_TTL_MS = 10 * 60 * 1000;

const SUGGESTIONS = [
  'Is everything OK at home?',
  'Are the doors locked?',
  'Who came to the door today?',
  'How is the air quality?',
  'Any unread alerts?',
];

const uid = () => Math.random().toString(36).slice(2) + Date.now().toString(36);

function storageKey(userId: string) {
  return `arduino888.chat.${userId}`;
}

function loadSession(userId: string): { messages: Message[]; cards: Record<string, CardState> } | null {
  try {
    const raw = window.sessionStorage.getItem(storageKey(userId));
    if (!raw) return null;
    const parsed = JSON.parse(raw);
    if (!Array.isArray(parsed?.messages)) return null;
    const cards: Record<string, CardState> = {};
    for (const [id, st] of Object.entries(parsed.cards || {}) as [string, CardState][]) {
      // A card that was waiting or mid-run when the page went away is not
      // offered again: the resident should ask afresh.
      cards[id] = st.s === 'idle' || st.s === 'running' ? { s: 'expired' } : st;
    }
    return { messages: parsed.messages, cards };
  } catch {
    return null;
  }
}

function saveSession(userId: string, messages: Message[], cards: Record<string, CardState>) {
  try {
    window.sessionStorage.setItem(storageKey(userId), JSON.stringify({ messages: messages.slice(-40), cards }));
  } catch {
    /* storage blocked or full */
  }
}

function cardOutcome(st: CardState | undefined): string {
  switch (st?.s) {
    case 'done': return 'the user pressed it and it succeeded';
    case 'failed': return 'the user pressed it and it failed';
    case 'running': return 'the user pressed it and it is in progress';
    case 'dismissed': return 'the user dismissed it';
    case 'expired': return 'it expired without being pressed';
    default: return 'not pressed yet';
  }
}

/** History for the model, with what became of each button folded in. */
function toTurns(messages: Message[], cards: Record<string, CardState>): ChatTurn[] {
  return messages
    .filter(m => m.text.trim() || m.actions.length)
    .map(m => {
      let content = m.text;
      for (const a of m.actions) {
        content += `\n\n[Button shown: ${actionCopy(a).title}; ${cardOutcome(cards[a.id])}.]`;
      }
      return { role: m.role, content: content.trim(), at: m.at };
    })
    .slice(-CHAT_LIMITS.maxTurns);
}

function ActionIcon({ kind }: { kind: ActionProposal['kind'] }) {
  const p = { size: 18, 'aria-hidden': true } as const;
  switch (kind) {
    case 'lock_door':
    case 'lock_all_doors': return <Lock {...p} />;
    case 'unlock_door':
    case 'unlock_all_doors': return <Unlock {...p} />;
    case 'mark_alerts_read': return <CheckCheck {...p} />;
    case 'stop_music': return <VolumeX {...p} />;
    case 'set_volume': return <Volume2 {...p} />;
  }
}

function ActionCard({
  action,
  state,
  onRun,
  onDismiss,
}: {
  action: ActionProposal;
  state: CardState;
  onRun: () => void;
  onDismiss: () => void;
}) {
  const copy = actionCopy(action);
  const live = state.s === 'idle' || state.s === 'running';
  return (
    <div className={`g-chat-action is-${state.s}`} role="group" aria-label={copy.title}>
      <div className="g-chat-action__head">
        <span className="g-chat-action__icon"><ActionIcon kind={action.kind} /></span>
        <div className="g-chat-action__copy">
          <strong>{copy.title}</strong>
          {copy.note && live && <small>{copy.note}</small>}
        </div>
      </div>
      {live && (
        <div className="g-chat-action__buttons">
          <button type="button" className="g-btn g-btn--primary g-chat-action__go" onClick={onRun} disabled={state.s === 'running'}>
            {state.s === 'running' ? copy.running : copy.button}
          </button>
          <button type="button" className="g-btn g-btn--ghost" onClick={onDismiss} disabled={state.s === 'running'}>
            Not now
          </button>
        </div>
      )}
      {state.s === 'done' && <p className="g-chat-action__result is-ok" role="status">{copy.done}</p>}
      {state.s === 'failed' && <p className="g-chat-action__result is-crit" role="status">{state.message}</p>}
      {state.s === 'dismissed' && <p className="g-chat-action__result">Not done.</p>}
      {state.s === 'expired' && <p className="g-chat-action__result">This button has expired. Ask again if you still need it.</p>}
    </div>
  );
}

export default function ChatWidget() {
  const { user, isAuthenticated } = useAuth();
  const pathname = usePathname();
  const userId = user?.id ? String(user.id) : '';

  const [open, setOpen] = useState(false);
  const [messages, setMessages] = useState<Message[]>([]);
  const [cards, setCards] = useState<Record<string, CardState>>({});
  const [input, setInput] = useState('');
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState<string | null>(null);
  const [now, setNow] = useState(() => Date.now());

  const abortRef = useRef<AbortController | null>(null);
  const logRef = useRef<HTMLDivElement>(null);
  const inputRef = useRef<HTMLTextAreaElement>(null);
  const launcherRef = useRef<HTMLButtonElement>(null);
  const loadedFor = useRef<string | null>(null);
  const panelId = useId();
  const titleId = useId();

  /* Restore this tab's conversation for this account; drop it on sign-out. */
  useEffect(() => {
    if (!userId) {
      abortRef.current?.abort();
      setMessages([]);
      setCards({});
      setOpen(false);
      loadedFor.current = null;
      return;
    }
    if (loadedFor.current === userId) return;
    loadedFor.current = userId;
    const saved = loadSession(userId);
    setMessages(saved?.messages ?? []);
    setCards(saved?.cards ?? {});
  }, [userId]);

  useEffect(() => {
    if (userId && loadedFor.current === userId) saveSession(userId, messages, cards);
  }, [userId, messages, cards]);

  /* Expire stale cards while the panel is open. */
  useEffect(() => {
    if (!open) return;
    setNow(Date.now());
    const t = window.setInterval(() => setNow(Date.now()), 30_000);
    return () => window.clearInterval(t);
  }, [open]);

  useEffect(() => {
    const log = logRef.current;
    if (log) log.scrollTop = log.scrollHeight;
  }, [messages, status, cards, open]);

  const close = useCallback(() => {
    setOpen(false);
    window.setTimeout(() => launcherRef.current?.focus(), 0);
  }, []);

  useEffect(() => {
    if (!open) return;
    const t = window.setTimeout(() => inputRef.current?.focus(), 60);
    const onKey = (e: KeyboardEvent) => {
      if (e.key !== 'Escape') return;
      // A page modal underneath handles its own Escape first.
      if (document.querySelector('.g-modal:not([hidden])')) return;
      close();
    };
    document.addEventListener('keydown', onKey);
    return () => {
      window.clearTimeout(t);
      document.removeEventListener('keydown', onKey);
    };
  }, [open, close]);

  useEffect(() => () => abortRef.current?.abort(), []);

  const send = useCallback(
    async (text: string, base: Message[] = messages) => {
      const q = text.trim().slice(0, CHAT_LIMITS.maxChars);
      if (!q || busy) return;

      const userMsg: Message = { id: uid(), role: 'user', text: q, actions: [], at: Date.now() };
      const reply: Message = { id: uid(), role: 'assistant', text: '', actions: [], at: Date.now() };
      const history = toTurns([...base, userMsg], cards);

      setMessages([...base, userMsg, reply]);
      setInput('');
      setBusy(true);
      setStatus('Thinking');

      const ctrl = new AbortController();
      abortRef.current = ctrl;
      const patch = (fn: (m: Message) => Message) =>
        setMessages(prev => prev.map(m => (m.id === reply.id ? fn(m) : m)));

      try {
        await streamChat(
          history,
          e => {
            switch (e.t) {
              case 'status':
                setStatus(e.text);
                break;
              case 'text':
                setStatus(null);
                patch(m => ({ ...m, text: m.text + e.d }));
                break;
              case 'reset':
                patch(m => ({ ...m, text: '' }));
                break;
              case 'action':
                setCards(prev => ({ ...prev, [e.action.id]: { s: 'idle' } }));
                patch(m => ({ ...m, actions: [...m.actions, e.action] }));
                break;
              case 'error':
                patch(m => ({ ...m, error: e.message }));
                break;
              case 'done':
                break;
            }
          },
          ctrl.signal,
        );
      } catch {
        if (!ctrl.signal.aborted) patch(m => ({ ...m, error: 'The answer was interrupted. Try again.' }));
      } finally {
        if (abortRef.current === ctrl) abortRef.current = null;
        // A stopped reply with nothing in it is just noise.
        setMessages(prev =>
          prev.filter(m => m.id !== reply.id || m.text.trim() || m.actions.length || m.error),
        );
        setBusy(false);
        setStatus(null);
      }
    },
    [busy, messages, cards],
  );

  const stop = () => abortRef.current?.abort();

  const retry = (assistantId: string) => {
    const idx = messages.findIndex(m => m.id === assistantId);
    const question = [...messages.slice(0, idx)].reverse().find(m => m.role === 'user');
    if (!question) return;
    // Drop the failed exchange and ask again.
    send(question.text, messages.slice(0, messages.lastIndexOf(question)));
  };

  const newChat = () => {
    abortRef.current?.abort();
    setMessages([]);
    setCards({});
    setInput('');
    inputRef.current?.focus();
  };

  const runCard = async (a: ActionProposal) => {
    setCards(prev => ({ ...prev, [a.id]: { s: 'running' } }));
    try {
      await runAction(a);
      setCards(prev => ({ ...prev, [a.id]: { s: 'done' } }));
    } catch (e) {
      const message = e instanceof Error && e.message ? e.message : 'That did not work. Try again from the Home page.';
      setCards(prev => ({ ...prev, [a.id]: { s: 'failed', message } }));
    }
  };

  const cardState = (a: ActionProposal, m: Message): CardState => {
    const st = cards[a.id] ?? { s: 'expired' };
    if (st.s === 'idle' && now - m.at > CARD_TTL_MS) return { s: 'expired' };
    return st;
  };

  if (!isAuthenticated || !user || pathname?.startsWith('/login')) return null;

  const firstName = (user.name || '').split(/\s+/)[0];
  const last = messages[messages.length - 1];
  const showStatus = busy && status && !(last?.role === 'assistant' && last.text);

  return (
    <>
      <button
        ref={launcherRef}
        type="button"
        className={`g-pane g-chat-launch${open ? ' is-open' : ''}`}
        aria-label="Open home assistant"
        aria-expanded={open}
        aria-controls={panelId}
        title="Home assistant"
        onClick={() => setOpen(true)}
      >
        {/* Hidden while the panel is open (CSS .is-open); the panel's own
            header button closes it and returns focus here. */}
        <MessageCircle size={22} aria-hidden="true" />
      </button>

      {open && (
        <section id={panelId} className="g-pane g-chat" role="dialog" aria-modal="false" aria-labelledby={titleId}>
          <header className="g-chat__head">
            <div>
              <h2 id={titleId}>Home assistant</h2>
              <p>Answers from your home&rsquo;s live data</p>
            </div>
            <div className="g-chat__head-actions">
              {messages.length > 0 && (
                <button type="button" className="g-icon-btn" onClick={newChat} aria-label="Start a new chat" title="New chat">
                  <RotateCcw size={16} aria-hidden="true" />
                </button>
              )}
              <button type="button" className="g-icon-btn" onClick={close} aria-label="Close" title="Close">
                <X size={17} aria-hidden="true" />
              </button>
            </div>
          </header>

          <div className="g-chat__log" ref={logRef} role="log" aria-live="polite" aria-relevant="additions text">
            {messages.length === 0 && (
              <div className="g-chat__empty">
                <p>
                  {firstName ? `Hi ${firstName}. ` : ''}Ask me about your home: doors, visitors, alerts, temperature or air
                  quality.
                </p>
                <div className="g-chat__suggest">
                  {SUGGESTIONS.map(s => (
                    <button key={s} type="button" className="g-filter" onClick={() => send(s)}>
                      {s}
                    </button>
                  ))}
                </div>
              </div>
            )}

            {messages.map(m =>
              m.role === 'user' ? (
                <div key={m.id} className="g-chat__msg is-user">
                  <p>{m.text}</p>
                </div>
              ) : (
                <div key={m.id} className="g-chat__msg is-assistant">
                  {m.text && <ChatMarkdown text={m.text} />}
                  {m.actions.map(a => (
                    <ActionCard
                      key={a.id}
                      action={a}
                      state={cardState(a, m)}
                      onRun={() => runCard(a)}
                      onDismiss={() => setCards(prev => ({ ...prev, [a.id]: { s: 'dismissed' } }))}
                    />
                  ))}
                  {m.error && (
                    <div className="g-chat__error" role="alert">
                      <span>{m.error}</span>
                      {!busy && (
                        <button type="button" className="g-btn g-btn--ghost" onClick={() => retry(m.id)}>
                          Try again
                        </button>
                      )}
                    </div>
                  )}
                </div>
              ),
            )}

            {showStatus && (
              <p className="g-chat__status" role="status">
                <span className="g-chat__dots" aria-hidden="true"><i /><i /><i /></span>
                {status}…
              </p>
            )}
          </div>

          <form
            className="g-chat__composer"
            onSubmit={e => {
              e.preventDefault();
              if (busy) stop();
              else send(input);
            }}
          >
            <label htmlFor={`${panelId}-input`} className="g-sr-only">Message</label>
            <textarea
              id={`${panelId}-input`}
              ref={inputRef}
              rows={1}
              value={input}
              maxLength={CHAT_LIMITS.maxChars}
              placeholder="Ask about your home"
              onChange={e => {
                setInput(e.target.value);
                e.target.style.height = 'auto';
                e.target.style.height = `${Math.min(e.target.scrollHeight, 140)}px`;
              }}
              onKeyDown={e => {
                if (e.key === 'Enter' && !e.shiftKey && !e.nativeEvent.isComposing) {
                  e.preventDefault();
                  if (!busy) send(input);
                }
              }}
            />
            <button
              type="submit"
              className="g-chat__send"
              aria-label={busy ? 'Stop answering' : 'Send'}
              title={busy ? 'Stop' : 'Send'}
              disabled={!busy && !input.trim()}
            >
              {busy ? <Square size={14} aria-hidden="true" fill="currentColor" /> : <ArrowUp size={18} aria-hidden="true" />}
            </button>
          </form>
          <p className="g-chat__foot">It can look things up, but only you can change things, by pressing a button.</p>
        </section>
      )}
    </>
  );
}
