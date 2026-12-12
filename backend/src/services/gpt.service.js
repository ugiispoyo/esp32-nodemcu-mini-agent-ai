import OpenAI from "openai";

import { getAgentPrompt } from "../prompts/agent.prompt.js";

import { getConversation, addConversationTurn } from "./memory.service.js";

import { generateOllamaResponse } from "./ollama.service.js";

// ==========================================
// 1. CONFIGURATION
// ==========================================

function getConfig() {
  return {
    enabled: process.env.AI_ENABLED !== "false",

    provider: (process.env.AI_PROVIDER || "ollama").toLowerCase(),

    openAIModel: process.env.OPENAI_MODEL || "gpt-4o-mini",

    maxOutputTokens: Number(process.env.OPENAI_MAX_OUTPUT_TOKENS || 200),

    maxResponseLength: Number(process.env.AI_MAX_RESPONSE_LENGTH || 350),
  };
}

// ==========================================
// 2. OPENAI CLIENT
// ==========================================

let openAIClient = null;

function getOpenAIClient() {
  if (!process.env.OPENAI_API_KEY) {
    throw new Error("OPENAI_API_KEY is missing");
  }

  if (!openAIClient) {
    openAIClient = new OpenAI({
      apiKey: process.env.OPENAI_API_KEY,

      timeout: Number(process.env.OPENAI_TIMEOUT_MS || 15000),

      maxRetries: 0,
    });
  }

  return openAIClient;
}

// ==========================================
// 3. CLEAN AI RESPONSE
// ==========================================

function cleanResponse(text) {
  const config = getConfig();

  let answer = String(text || "");

  answer = answer

    // Remove unwanted reasoning tags.
    .replace(/<think>[\s\S]*?<\/think>/gi, "")

    // Remove markdown.
    .replace(/\*\*/g, "")
    .replace(/`/g, "")

    // Normalize whitespace.
    .replace(/\s+/g, " ")

    .trim();

  // Limit response length for OLED.
  if (answer.length > config.maxResponseLength) {
    const shortened = answer.slice(0, config.maxResponseLength - 3);

    const lastSpace = shortened.lastIndexOf(" ");

    answer =
      (lastSpace > 0 ? shortened.slice(0, lastSpace) : shortened) + "...";
  }

  return answer;
}

// ==========================================
// 4. OPENAI PROVIDER
// ==========================================

async function generateOpenAIResponse({ systemPrompt, messages }) {
  const config = getConfig();

  const client = getOpenAIClient();

  const response = await client.responses.create({
    model: config.openAIModel,

    instructions: systemPrompt,

    input: messages,

    max_output_tokens: config.maxOutputTokens,

    store: false,
  });

  if (response.status !== "completed") {
    throw new Error(`OpenAI response status: ${response.status}`);
  }

  return {
    success: true,

    provider: "openai",

    model: config.openAIModel,

    responseId: response.id,

    answer: response.output_text,

    usage: {
      inputTokens: response.usage?.input_tokens || 0,

      outputTokens: response.usage?.output_tokens || 0,

      totalTokens: response.usage?.total_tokens || 0,
    },

    metrics: null,
  };
}

// ==========================================
// 5. MULTI PROVIDER AI RESPONSE
// ==========================================

export async function generateAIResponse({ deviceId, question }) {
  const config = getConfig();

  if (!config.enabled) {
    throw new Error("AI is disabled");
  }

  if (!deviceId) {
    throw new Error("Device ID is required");
  }

  const text = String(question || "").trim();

  if (!text) {
    throw new Error("Question is empty");
  }

  if (text.length > 2000) {
    throw new Error("Question too long");
  }

  const startedAt = Date.now();

  // ========================================
  // GET CONVERSATION HISTORY
  // ========================================

  const history = getConversation(deviceId);

  const messages = [
    ...history,

    {
      role: "user",
      content: text,
    },
  ];

  const systemPrompt = getAgentPrompt();

  console.log();

  console.log("====================================");

  console.log("[AI] Generating response");

  console.log("[AI] Provider:", config.provider);

  console.log("[AI] Device:", deviceId);

  console.log("[AI] Memory messages:", history.length);

  console.log("[AI] Question:", text);

  // ========================================
  // SELECT PROVIDER
  // ========================================

  let result;

  switch (config.provider) {
    case "ollama":
      result = await generateOllamaResponse({
        systemPrompt,
        messages,
      });

      break;

    case "openai":
      result = await generateOpenAIResponse({
        systemPrompt,
        messages,
      });

      break;

    default:
      throw new Error(`Unsupported AI provider: ${config.provider}`);
  }

  // ========================================
  // VALIDATE AI RESPONSE
  // ========================================

  const answer = cleanResponse(result.answer);

  if (!answer) {
    throw new Error("AI returned an empty response");
  }

  // ========================================
  // SAVE CONVERSATION MEMORY
  // ========================================

  addConversationTurn({
    deviceId,
    question: text,
    answer,
  });

  // ========================================
  // STANDARD RESPONSE FORMAT
  // ========================================

  const output = {
    success: true,

    deviceId,

    provider: result.provider,

    question: text,

    answer,

    model: result.model,

    responseId: result.responseId,

    processingTimeMs: Date.now() - startedAt,

    usage: result.usage,

    metrics: result.metrics,

    createdAt: new Date().toISOString(),
  };

  // ========================================
  // LOG RESULT
  // ========================================

  console.log();

  console.log("[AI] Provider:", output.provider);

  console.log("[AI] Model:", output.model);

  console.log("[AI] Answer:", output.answer);

  console.log("[AI] Processing time:", output.processingTimeMs, "ms");

  console.log("[AI] Total tokens:", output.usage.totalTokens);

  console.log("====================================");

  console.log();

  return output;
}
