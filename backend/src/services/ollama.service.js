import { randomUUID } from "node:crypto";

function parseKeepAlive(value) {
  const raw = String(value ?? "30m").trim();

  if (/^-?\d+$/.test(raw)) {
    return Number(raw);
  }

  return raw || "30m";
}

// ==========================================
// 1. CONFIGURATION
// ==========================================

function getConfig() {
  return {
    baseURL: (process.env.OLLAMA_BASE_URL || "http://127.0.0.1:11434").replace(
      /\/+$/,
      "",
    ),

    model: process.env.OLLAMA_MODEL || "qwen3:4b-instruct",

    timeout: Number(process.env.OLLAMA_TIMEOUT_MS || 60000),
    
    keepAlive: parseKeepAlive(process.env.OLLAMA_KEEP_ALIVE),

    temperature: Number(process.env.OLLAMA_TEMPERATURE || 0.3),

    maxTokens: Number(process.env.OLLAMA_MAX_TOKENS || 150),

    contextSize: Number(process.env.OLLAMA_CONTEXT_SIZE || 4096),
  };
}

// ==========================================
// 2. HEALTH CHECK
// ==========================================

export async function checkOllamaHealth() {
  const config = getConfig();

  try {
    const response = await fetch(`${config.baseURL}/api/tags`, {
      signal: AbortSignal.timeout(3000),
    });

    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }

    const data = await response.json();

    const models = (data.models || []).map((item) => item.name);

    const modelAvailable = models.includes(config.model);

    return {
      available: true,
      provider: "ollama",
      model: config.model,
      modelAvailable,
      models,
    };
  } catch (error) {
    return {
      available: false,
      provider: "ollama",
      model: config.model,
      message: error.message,
    };
  }
}

// ==========================================
// 3. GENERATE AI RESPONSE
// ==========================================

export async function generateOllamaResponse({ systemPrompt, messages }) {
  const config = getConfig();

  const startedAt = Date.now();

  console.log("[OLLAMA] Generating response...");

  console.log("[OLLAMA] Model:", config.model);

  const payload = {
    model: config.model,

    stream: false,

    keep_alive: config.keepAlive,

    messages: [
      {
        role: "system",
        content: systemPrompt,
      },
      ...messages,
    ],

    options: {
      temperature: config.temperature,

      num_predict: config.maxTokens,

      num_ctx: config.contextSize,
    },
  };

  // ========================================
  // SEND REQUEST TO OLLAMA
  // ========================================

  let response;

  try {
    response = await fetch(`${config.baseURL}/api/chat`, {
      method: "POST",

      headers: {
        "Content-Type": "application/json",
      },

      body: JSON.stringify(payload),

      signal: AbortSignal.timeout(config.timeout),
    });
  } catch (error) {
    console.error("[OLLAMA] Connection failed:", error.message);

    throw new Error(`Cannot connect to Ollama: ${error.message}`, {
      cause: error,
    });
  }

  // ========================================
  // VALIDATE RESPONSE
  // ========================================

  if (!response.ok) {
    const errorBody = await response.text();

    throw new Error(`Ollama HTTP ${response.status}: ${errorBody}`);
  }

  const data = await response.json();

  if (data.error) {
    throw new Error(data.error);
  }

  if (data.done !== true) {
    throw new Error("Ollama response is incomplete");
  }

  const answer = String(data.message?.content || "").trim();

  if (!answer) {
    throw new Error("Ollama returned an empty response");
  }

  // ========================================
  // PERFORMANCE METRICS
  // ========================================

  const inputTokens = data.prompt_eval_count || 0;

  const outputTokens = data.eval_count || 0;

  const generationSeconds = (data.eval_duration || 0) / 1e9;

  const tokensPerSecond =
    generationSeconds > 0
      ? Number((outputTokens / generationSeconds).toFixed(2))
      : 0;

  const metrics = {
    processingTimeMs: Date.now() - startedAt,

    loadTimeMs: Math.round((data.load_duration || 0) / 1e6),

    inferenceTimeMs: Math.round((data.eval_duration || 0) / 1e6),

    tokensPerSecond,

    doneReason: data.done_reason || null,
  };

  console.log("[OLLAMA] Response:", answer);

  console.log("[OLLAMA] Processing time:", metrics.processingTimeMs, "ms");

  console.log("[OLLAMA] Tokens/sec:", metrics.tokensPerSecond);

  // ========================================
  // RETURN STANDARD RESPONSE
  // ========================================

  return {
    success: true,

    provider: "ollama",

    model: config.model,

    responseId: randomUUID(),

    answer,

    usage: {
      inputTokens,

      outputTokens,

      totalTokens: inputTokens + outputTokens,
    },

    metrics,
  };
}
