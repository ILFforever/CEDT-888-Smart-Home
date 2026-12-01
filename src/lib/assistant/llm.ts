/**
 * Client for the department LLM gateway (LiteLLM, OpenAI-compatible).
 *
 * Gateway rules this follows:
 *   - base URL ends in /v1; the model is exactly "qwen3.5"
 *   - qwen3.5 is a reasoning model and its thinking is paid out of
 *     max_tokens, so the budget is never below 1024
 *   - 429 is a rate limit: back off 1, 2, 4, 8 s (or Retry-After) and retry
 *   - "budget exceeded" is not a rate limit: do not retry, tell an admin
 *   - the key lives only in server env vars and never reaches the browser
 */

export interface LlmMessage {
  role: 'system' | 'user' | 'assistant' | 'tool';
  content: string | null;
  tool_calls?: LlmToolCall[];
  tool_call_id?: string;
}

export interface LlmToolCall {
  id: string;
  type: 'function';
  function: { name: string; arguments: string };
}

export interface LlmRoundResult {
  content: string;
  toolCalls: LlmToolCall[];
  finishReason: string | null;
}

export class LlmError extends Error {
  constructor(
    public kind: 'not_configured' | 'budget' | 'rate_limited' | 'auth' | 'upstream',
    message: string,
  ) {
    super(message);
  }
}

export function llmConfig() {
  const baseUrl = (process.env.LLM_BASE_URL || 'https://llm.nattee.net/v1').replace(/\/+$/, '');
  const apiKey = process.env.LLM_API_KEY || '';
  const model = process.env.LLM_MODEL || 'qwen3.5';
  return { baseUrl, apiKey, model };
}

const sleep = (ms: number, signal?: AbortSignal) =>
  new Promise<void>((resolve, reject) => {
    const t = setTimeout(resolve, ms);
    signal?.addEventListener(
      'abort',
      () => {
        clearTimeout(t);
        reject(new DOMException('Aborted', 'AbortError'));
      },
      { once: true },
    );
  });

async function post(body: unknown, signal?: AbortSignal): Promise<Response> {
  const { baseUrl, apiKey } = llmConfig();
  if (!apiKey) throw new LlmError('not_configured', 'LLM_API_KEY is not set');

  for (let attempt = 0; ; attempt++) {
    const res = await fetch(`${baseUrl}/chat/completions`, {
      method: 'POST',
      headers: { Authorization: `Bearer ${apiKey}`, 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
      signal,
      cache: 'no-store',
    });
    if (res.ok) return res;

    const text = await res.text().catch(() => '');
    if (/budget/i.test(text)) throw new LlmError('budget', 'The assistant has used up its budget.');
    if (res.status === 401 || res.status === 403) throw new LlmError('auth', `Gateway refused the key (${res.status})`);
    if (res.status === 429) {
      if (attempt >= 4) throw new LlmError('rate_limited', 'Rate limited by the gateway');
      const ra = parseFloat(res.headers.get('retry-after') || '');
      await sleep((Number.isFinite(ra) ? Math.min(ra, 20) : 2 ** attempt) * 1000, signal);
      continue;
    }
    if (res.status >= 500 && attempt < 1) {
      await sleep(1000, signal);
      continue;
    }
    throw new LlmError('upstream', `Gateway error ${res.status}: ${text.slice(0, 300)}`);
  }
}

/**
 * One streamed completion. Answer text is passed to `onText` as it arrives;
 * reasoning is reported only as a signal (`onThinking`) and never kept, since
 * residents should not see raw model reasoning.
 */
export async function streamRound(opts: {
  messages: LlmMessage[];
  tools?: unknown[];
  maxTokens: number;
  signal?: AbortSignal;
  onText?: (delta: string) => void;
  onThinking?: () => void;
}): Promise<LlmRoundResult> {
  const { model } = llmConfig();
  const res = await post(
    {
      model,
      messages: opts.messages,
      ...(opts.tools?.length ? { tools: opts.tools, tool_choice: 'auto' } : {}),
      max_tokens: Math.max(1024, opts.maxTokens),
      temperature: 0.3,
      stream: true,
    },
    opts.signal,
  );
  if (!res.body) throw new LlmError('upstream', 'Gateway sent no body');

  const reader = res.body.getReader();
  const dec = new TextDecoder();
  let buf = '';
  let content = '';
  let finishReason: string | null = null;
  const calls = new Map<number, LlmToolCall>();

  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    buf += dec.decode(value, { stream: true });
    let nl: number;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const line = buf.slice(0, nl).trim();
      buf = buf.slice(nl + 1);
      if (!line.startsWith('data:')) continue;
      const data = line.slice(5).trim();
      if (!data || data === '[DONE]') continue;
      let j: any;
      try {
        j = JSON.parse(data);
      } catch {
        continue;
      }
      if (j.error) {
        const msg = j.error.message || JSON.stringify(j.error);
        if (/budget/i.test(msg)) throw new LlmError('budget', 'The assistant has used up its budget.');
        throw new LlmError('upstream', msg);
      }
      const ch = j.choices?.[0];
      if (!ch) continue;
      const d = ch.delta || {};
      if (d.reasoning_content || d.reasoning) opts.onThinking?.();
      if (typeof d.content === 'string' && d.content) {
        content += d.content;
        opts.onText?.(d.content);
      }
      if (Array.isArray(d.tool_calls)) {
        for (const tc of d.tool_calls) {
          const i = typeof tc.index === 'number' ? tc.index : 0;
          const cur = calls.get(i) ?? { id: '', type: 'function' as const, function: { name: '', arguments: '' } };
          if (tc.id) cur.id = tc.id;
          if (tc.function?.name) cur.function.name += tc.function.name;
          if (tc.function?.arguments) cur.function.arguments += tc.function.arguments;
          calls.set(i, cur);
        }
      }
      if (ch.finish_reason) finishReason = ch.finish_reason;
    }
  }

  const toolCalls = [...calls.entries()]
    .sort(([a], [b]) => a - b)
    .map(([i, c]) => ({ ...c, id: c.id || `call_${i}` }))
    .filter(c => c.function.name);
  return { content, toolCalls, finishReason };
}
