import { randomUUID } from 'node:crypto';
import { BackendError, verifyUser, when } from '@/lib/assistant/backend';
import { LlmError, llmConfig, streamRound, type LlmMessage } from '@/lib/assistant/llm';
import { systemPrompt } from '@/lib/assistant/prompt';
import { homeSnapshot, runTool, statusFor, toolSchemas } from '@/lib/assistant/tools';
import { CHAT_LIMITS, type ChatErrorCode, type ChatStreamEvent, type ChatTurn } from '@/lib/assistant/types';

/**
 * POST /api/chat — the home assistant.
 *
 * Runs the tool loop on the server, where the gateway key lives, and streams
 * newline-delimited JSON events to the widget. Data lookups use the caller's
 * own backend token. Actions are never executed here: a suggest_action call
 * becomes an `action` event and the browser decides, on a user click.
 */

export const maxDuration = 120;

const MAX_ROUNDS = 6;
const MAX_TOKENS = 4096;
const TOOL_RESULT_CHARS = 8000;

/* A light per-user brake. Per instance, so it is a guard against a stuck
   client or a script, not an exact quota — the gateway budget is that. */
const RATE = { windowMs: 60_000, max: 15 };
const recent = new Map<string, number[]>();
function overLimit(userId: string): boolean {
  const now = Date.now();
  const hits = (recent.get(userId) ?? []).filter(t => now - t < RATE.windowMs);
  hits.push(now);
  recent.set(userId, hits);
  if (recent.size > 5000) recent.clear();
  return hits.length > RATE.max;
}

function json(status: number, code: ChatErrorCode, message: string) {
  return Response.json({ error: { code, message } }, { status });
}

function readToken(req: Request): string | null {
  const auth = req.headers.get('authorization');
  if (auth?.startsWith('Bearer ')) return auth.slice(7).trim() || null;
  const cookie = req.headers.get('cookie') || '';
  const m = cookie.match(/(?:^|;\s*)auth_token=([^;]+)/);
  return m ? decodeURIComponent(m[1]) : null;
}

function parseTurns(body: any): ChatTurn[] | null {
  if (!body || !Array.isArray(body.messages)) return null;
  const turns: ChatTurn[] = [];
  for (const m of body.messages) {
    if (!m || (m.role !== 'user' && m.role !== 'assistant') || typeof m.content !== 'string') return null;
    const content = m.content.slice(0, CHAT_LIMITS.maxChars).trim();
    const at = typeof m.at === 'number' && Number.isFinite(m.at) ? m.at : undefined;
    if (content) turns.push({ role: m.role, content, at });
  }
  const trimmed = turns.slice(-CHAT_LIMITS.maxTurns);
  while (trimmed.length && trimmed[0].role !== 'user') trimmed.shift();
  if (!trimmed.length || trimmed[trimmed.length - 1].role !== 'user') return null;
  return trimmed;
}

export async function POST(req: Request) {
  if (!llmConfig().apiKey) {
    return json(503, 'not_configured', 'The assistant is not set up yet. An admin needs to add the LLM_API_KEY setting.');
  }

  const token = readToken(req);
  if (!token) return json(401, 'unauthorized', 'Please sign in again.');

  let body: unknown;
  try {
    body = await req.json();
  } catch {
    return json(400, 'bad_request', 'Invalid request.');
  }
  const turns = parseTurns(body);
  if (!turns) return json(400, 'bad_request', 'Invalid request.');

  let user;
  try {
    user = await verifyUser(token);
  } catch {
    return json(502, 'upstream', 'The home server is not responding. Try again in a moment.');
  }
  if (!user) return json(401, 'unauthorized', 'Your session has ended. Please sign in again.');
  if (overLimit(user.id || token)) {
    return json(429, 'rate_limited', 'That is a lot of questions at once. Wait a minute and try again.');
  }

  const signal = req.signal;
  const encoder = new TextEncoder();

  const stream = new ReadableStream<Uint8Array>({
    async start(controller) {
      let closed = false;
      const send = (e: ChatStreamEvent) => {
        if (closed) return;
        try {
          controller.enqueue(encoder.encode(JSON.stringify(e) + '\n'));
        } catch {
          closed = true;
        }
      };

      const tools = toolSchemas(user);
      const ctx: Parameters<typeof runTool>[2] = { token, user, signal };

      /* Earlier answers carry the time they were given, so the model can see
         they describe the home as it was, not as it is. */
      const history: LlmMessage[] = turns.map(t => {
        const stamp = t.role === 'assistant' && t.at ? when(t.at) : null;
        return {
          role: t.role,
          content: stamp ? `${t.content}\n\n[Answered ${stamp}. The home may have changed since.]` : t.content,
        };
      });

      try {
        send({ t: 'status', text: 'Checking your home' });
        let snapshot: Record<string, unknown> | null = null;
        try {
          snapshot = await homeSnapshot(ctx);
        } catch (e) {
          if (signal.aborted || (e instanceof BackendError && e.status === 401)) throw e;
          console.error('[chat] snapshot failed:', e);
        }
        const messages: LlmMessage[] = [{ role: 'system', content: systemPrompt(user, snapshot) }, ...history];

        let answered = false;
        for (let round = 0; round < MAX_ROUNDS && !answered; round++) {
          const lastRound = round === MAX_ROUNDS - 1;
          let budget = MAX_TOKENS;
          let streamedText = false;
          let thinkingShown = false;

          // A reasoning model can spend its whole budget thinking and return
          // nothing. Retry that once with more room.
          let result;
          for (let attempt = 0; attempt < 2; attempt++) {
            streamedText = false;
            result = await streamRound({
              messages,
              tools: lastRound ? undefined : tools,
              maxTokens: budget,
              signal,
              onThinking: () => {
                if (!thinkingShown && !streamedText) {
                  thinkingShown = true;
                  send({ t: 'status', text: 'Thinking' });
                }
              },
              onText: d => {
                // Leading whitespace before a tool call is noise.
                if (!streamedText && !d.trim()) return;
                streamedText = true;
                send({ t: 'text', d });
              },
            });
            if (result.finishReason === 'length' && !result.content.trim() && !result.toolCalls.length) {
              budget *= 2;
              continue;
            }
            break;
          }
          if (!result) break;

          if (result.toolCalls.length) {
            messages.push({ role: 'assistant', content: result.content || null, tool_calls: result.toolCalls });
            let allButtonsShown = true;
            for (const call of result.toolCalls) {
              send({ t: 'status', text: statusFor(call.function.name) });
              const out = await runTool(call.function.name, call.function.arguments, ctx);
              if (out.action) send({ t: 'action', action: { ...out.action, id: randomUUID() } });
              if (call.function.name !== 'suggest_action' || !out.action) allButtonsShown = false;
              let text = JSON.stringify(out.content);
              if (text.length > TOOL_RESULT_CHARS) text = text.slice(0, TOOL_RESULT_CHARS) + '…(truncated)';
              messages.push({ role: 'tool', tool_call_id: call.id, content: text });
            }
            /* The model often writes its whole answer and asks for the buttons
               in the same step ("…Press the button below to lock it."). That
               answer is finished: keep it, show the buttons under it, and stop.
               Going round again only made it repeat itself — and the reset
               below used to throw the answer away, leaving one stray line. */
            if (streamedText && allButtonsShown) {
              answered = true;
              continue;
            }
            /* Otherwise the text was a preamble to a lookup ("Let me check…"),
               or a button it promised was not shown (the door was already
               locked). Drop it; the next round answers from the results. */
            if (streamedText) send({ t: 'reset' });
            continue;
          }

          if (!result.content.trim()) {
            send({ t: 'error', code: 'empty', message: 'The assistant could not finish that answer. Try asking again.' });
          }
          answered = true;
        }
        if (!answered) {
          send({ t: 'error', code: 'empty', message: 'That needed too many lookups. Try a more specific question.' });
        }
        send({ t: 'done' });
      } catch (e) {
        if (signal.aborted) {
          // The user pressed Stop or closed the panel.
        } else if (e instanceof LlmError) {
          const map: Record<LlmError['kind'], [ChatErrorCode, string]> = {
            budget: ['budget', 'The assistant has used up its budget for now. Ask an admin to check the LLM gateway budget.'],
            rate_limited: ['rate_limited', 'The assistant is busy right now. Try again in a moment.'],
            not_configured: ['not_configured', 'The assistant is not set up yet. An admin needs to add the LLM_API_KEY setting.'],
            auth: ['not_configured', 'The assistant’s key was refused. An admin needs to check the LLM_API_KEY setting.'],
            upstream: ['upstream', 'The assistant is not responding right now. Try again in a moment.'],
          };
          console.error('[chat] llm error:', e.kind, e.message);
          const [code, message] = map[e.kind];
          send({ t: 'error', code, message });
        } else if (e instanceof BackendError && e.status === 401) {
          send({ t: 'error', code: 'unauthorized', message: 'Your session has ended. Please sign in again.' });
        } else {
          console.error('[chat] error:', e);
          send({ t: 'error', code: 'upstream', message: 'Something went wrong. Try again in a moment.' });
        }
      } finally {
        closed = true;
        try {
          controller.close();
        } catch {
          /* already closed */
        }
      }
    },
  });

  return new Response(stream, {
    headers: {
      'Content-Type': 'application/x-ndjson; charset=utf-8',
      'Cache-Control': 'no-store, no-transform',
      'X-Accel-Buffering': 'no',
    },
  });
}
