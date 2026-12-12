import OpenAI from "openai";

import { getAgentPrompt } from "../prompts/agent.prompt.js";

import { getConversation, addConversationTurn } from "./memory.service.js";

// ==========================================
// OPENAI CLIENT
// ==========================================

let client = null;

function getOpenAIClient() {
  if (!process.env.OPENAI_API_KEY) {
    throw new Error("OPENAI_API_KEY is missing");
  }

  if (!client) {
    client = new OpenAI({
      apiKey: process.env.OPENAI_API_KEY,

      timeout: Number(process.env.OPENAI_TIMEOUT_MS || 15000),

      maxRetries: 0,
    });
  }

  return client;
}

// ==========================================
// CONFIGURATION
// ==========================================

function getConfig() {
  return {
    enabled: process.env.AI_ENABLED !== "false",

    model: process.env.OPENAI_MODEL || "gpt-4o-mini",

    maxOutputTokens: Number(process.env.OPENAI_MAX_OUTPUT_TOKENS || 200),

    maxResponseLength: Number(process.env.AI_MAX_RESPONSE_LENGTH || 350),
  };
}

// ==========================================
// CLEAN RESPONSE
// ==========================================

function cleanResponse(text) {
  const config = getConfig();

  let result = String(text || "").trim();

  result = result
    .replace(/\*\*/g, "")
    .replace(/`/g, "")
    .replace(/\s+/g, " ")
    .trim();

  if (result.length > config.maxResponseLength) {
    const shortened = result.slice(0, config.maxResponseLength - 3);

    const lastSpace = shortened.lastIndexOf(" ");

    result =
      (lastSpace > 0 ? shortened.slice(0, lastSpace) : shortened) + "...";
  }

  return result;
}

// ==========================================
// GPT RESPONSE
// ==========================================

export async function generateAIResponse({ deviceId, question }) {
  const config = getConfig();

  if (!config.enabled) {
    throw new Error("AI is disabled");
  }

  const text = String(question || "").trim();

  if (!text) {
    throw new Error("Question is empty");
  }

  if (text.length > 2000) {
    throw new Error("Question too long");
  }

  const started = Date.now();

  const openai = getOpenAIClient();

  const history = getConversation(deviceId);

  const messages = [
    ...history,

    {
      role: "user",
      content: text,
    },
  ];

  console.log();
  console.log("[GPT] Generating response");

  console.log("[GPT] Device:", deviceId);

  console.log("[GPT] Model:", config.model);

  console.log("[GPT] Memory messages:", history.length);

  // ========================================
  // REQUEST OPENAI
  // ========================================

  const response = await openai.responses.create({
    model: config.model,

    instructions: getAgentPrompt(),

    input: messages,

    max_output_tokens: config.maxOutputTokens,

    store: false,
  });

  if (response.status !== "completed") {
    throw new Error(`GPT response status: ${response.status}`);
  }

  const answer = cleanResponse(response.output_text);

  if (!answer) {
    throw new Error("GPT returned an empty response");
  }

  // ========================================
  // SAVE MEMORY
  // ========================================

  addConversationTurn({
    deviceId,
    question: text,
    answer,
  });

  // ========================================
  // RETURN RESULT
  // ========================================

  const result = {
    success: true,

    deviceId,

    question: text,

    answer,

    model: config.model,

    responseId: response.id,

    processingTimeMs: Date.now() - started,

    usage: {
      inputTokens: response.usage?.input_tokens || 0,

      outputTokens: response.usage?.output_tokens || 0,

      totalTokens: response.usage?.total_tokens || 0,
    },

    createdAt: new Date().toISOString(),
  };

  console.log("[GPT] Response:", answer);

  console.log("[GPT] Processing time:", result.processingTimeMs, "ms");

  console.log("[GPT] Total tokens:", result.usage.totalTokens);

  return result;
}
