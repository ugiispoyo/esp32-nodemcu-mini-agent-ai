import fs from "node:fs/promises";
import path from "node:path";

import { generateAIResponse } from "./gpt.service.js";

const RECORDINGS_DIR = path.resolve("recordings");

// ==========================================
// AGENT STATE
// ==========================================

const agentStates = new Map();

// ==========================================
// UPDATE STATE
// ==========================================

export function updateAgentState(deviceId, data) {
  const state = {
    deviceId,

    ...data,

    updatedAt: new Date().toISOString(),
  };

  agentStates.set(deviceId, state);

  return state;
}

// ==========================================
// GET LATEST STATE
// ==========================================

export function getAgentState(deviceId) {
  return (
    agentStates.get(deviceId) || {
      deviceId,

      status: "idle",

      question: null,

      answer: null,

      updatedAt: null,
    }
  );
}

// ==========================================
// GENERATE RESPONSE
// ==========================================

export async function processAgent({ recordingId, deviceId, transcription }) {
  if (process.env.AI_ENABLED === "false") {
    return {
      success: true,
      status: "disabled",
    };
  }

  // ========================================
  // VALIDATE SPEECH
  // ========================================

  if (!transcription.accepted) {
    updateAgentState(deviceId, {
      status: "ignored",

      recordingId,

      reason: transcription.reason || "no_human_speech",
    });

    return {
      success: true,
      status: "ignored",
    };
  }

  const question = String(transcription.text || "").trim();

  if (!question) {
    return {
      success: false,
      status: "empty_question",
    };
  }

  const directory = path.join(RECORDINGS_DIR, recordingId);

  // ========================================
  // THINKING STATE
  // ========================================

  updateAgentState(deviceId, {
    status: "thinking",

    recordingId,

    question,

    answer: null,
  });

  try {
    console.log();
    console.log("[AGENT] Thinking...");

    // ======================================
    // CALL GPT
    // ======================================

    const result = await generateAIResponse({
      deviceId,
      question,
    });

    // ======================================
    // SAVE RESPONSE
    // ======================================

    const agentResponse = {
      ...result,

      recordingId,

      status: "completed",
    };

    await fs.writeFile(
      path.join(directory, "ai-response.json"),

      JSON.stringify(agentResponse, null, 2),

      "utf8",
    );

    await fs.writeFile(
      path.join(directory, "ai-response.txt"),

      result.answer,

      "utf8",
    );

    // ======================================
    // UPDATE AGENT STATE
    // ======================================

    updateAgentState(deviceId, {
      status: "completed",

      recordingId,

      question,

      answer: result.answer,

      model: result.model,

      processingTimeMs: result.processingTimeMs,
    });

    // ======================================
    // PRINT CONVERSATION
    // ======================================

    console.log();

    console.log("====================================");

    console.log("USER:", question);

    console.log();

    console.log("ROBOT:", result.answer);

    console.log("====================================");

    console.log();

    return agentResponse;
  } catch (error) {
    console.error("[AGENT] GPT failed:", error.message);

    const errorResponse = {
      success: false,

      recordingId,

      deviceId,

      status: "error",

      question,

      message: error.message,

      createdAt: new Date().toISOString(),
    };

    updateAgentState(deviceId, {
      status: "error",

      recordingId,

      question,

      answer: "Maaf, saya gagal memproses pertanyaan.",
    });

    await fs
      .writeFile(
        path.join(directory, "ai-error.json"),

        JSON.stringify(errorResponse, null, 2),

        "utf8",
      )
      .catch(console.error);

    return errorResponse;
  }
}
