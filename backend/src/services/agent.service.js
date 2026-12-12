import fs from "node:fs/promises";
import path from "node:path";

import { generateAIResponse } from "./gpt.service.js";

import { generateTTS } from "./tts.service.js";

const RECORDINGS_DIR = path.resolve("recordings");

// ==========================================
// 1. AGENT STATE
// ==========================================

const agentStates = new Map();

const recordingStates = new Map();

const STATE_TTL_MS = 30 * 60 * 1000;

// ==========================================
// 2. UPDATE STATE
// ==========================================

export function updateAgentState(deviceId, data) {
  const state = {
    deviceId,

    ...data,

    updatedAt: new Date().toISOString(),
  };

  agentStates.set(deviceId, state);

  if (state.recordingId) {
    recordingStates.set(state.recordingId, state);
  }

  console.log("[AGENT] State:", state.status);

  return state;
}

// ==========================================
// 3. GET LATEST DEVICE STATE
// ==========================================

export function getAgentState(deviceId) {
  return (
    agentStates.get(deviceId) || {
      deviceId,

      status: "idle",

      question: null,

      answer: null,

      audio: null,

      updatedAt: null,
    }
  );
}

// ==========================================
// 4. GET SPECIFIC RECORDING STATE
// ==========================================

export function getRecordingState(deviceId, recordingId) {
  const state = recordingStates.get(recordingId);

  if (!state || state.deviceId !== deviceId) {
    return null;
  }

  return state;
}

// ==========================================
// 5. CLEANUP OLD STATES
// ==========================================

setInterval(() => {
  const now = Date.now();

  for (const [id, state] of recordingStates) {
    if (now - Date.parse(state.updatedAt) > STATE_TTL_MS) {
      recordingStates.delete(id);
    }
  }

  for (const [id, state] of agentStates) {
    if (now - Date.parse(state.updatedAt) > STATE_TTL_MS) {
      agentStates.delete(id);
    }
  }
}, 60000).unref();

// ==========================================
// 6. PROCESS AGENT
// ==========================================

export async function processAgent({ recordingId, deviceId, transcription }) {
  if (process.env.AI_ENABLED === "false") {
    return updateAgentState(deviceId, {
      recordingId,

      status: "disabled",

      question: null,

      answer: null,
    });
  }

  // ========================================
  // VALIDATE HUMAN SPEECH
  // ========================================

  if (!transcription.accepted) {
    return updateAgentState(deviceId, {
      recordingId,

      status: "ignored",

      reason: transcription.reason || "no_human_speech",

      answer: null,
    });
  }

  const question = String(transcription.text || "").trim();

  if (!question) {
    return updateAgentState(deviceId, {
      recordingId,

      status: "ignored",

      reason: "empty_question",

      answer: null,
    });
  }

  const directory = path.join(RECORDINGS_DIR, recordingId);

  const startedAt = Date.now();

  let answer = null;

  // ========================================
  // THINKING STATE
  // ========================================

  updateAgentState(deviceId, {
    recordingId,

    status: "thinking",

    question,

    answer: null,

    audio: null,
  });

  try {
    // ======================================
    // STEP 1: GENERATE AI RESPONSE
    // ======================================

    const aiResult = await generateAIResponse({
      deviceId,
      question,
    });

    answer = aiResult.answer;

    // Preserve AI response before TTS.

    await fs.writeFile(
      path.join(directory, "ai-response.txt"),

      answer,

      "utf8",
    );

    await fs.writeFile(
      path.join(directory, "ai-response.json"),

      JSON.stringify(
        {
          ...aiResult,
          recordingId,
          status: "completed",
        },
        null,
        2,
      ),

      "utf8",
    );

    // ======================================
    // STEP 2: TTS PROCESSING STATE
    // ======================================

    updateAgentState(deviceId, {
      recordingId,

      status: "generating_audio",

      question,

      answer,

      audio: null,
    });

    // ======================================
    // STEP 3: GENERATE SPEECH
    // ======================================

    const ttsResult = await generateTTS({
      recordingId,
      text: answer,
    });

    // ======================================
    // STEP 4: FINAL RESPONSE
    // ======================================

    const result = {
      success: true,

      recordingId,

      deviceId,

      status: "completed",

      provider: aiResult.provider,

      model: aiResult.model,

      question,

      answer,

      audio: ttsResult.enabled ? ttsResult : null,

      timings: {
        aiProcessingMs: aiResult.processingTimeMs,

        ttsProcessingMs: ttsResult.processingTimeMs || 0,

        totalProcessingMs: Date.now() - startedAt,
      },

      createdAt: new Date().toISOString(),
    };

    // ======================================
    // STEP 5: SAVE FINAL RESULT
    // ======================================

    await fs.writeFile(
      path.join(directory, "agent-response.json"),

      JSON.stringify(result, null, 2),

      "utf8",
    );

    // ======================================
    // STEP 6: AUDIO READY
    // ======================================

    updateAgentState(deviceId, result);

    console.log();
    console.log("====================================");

    console.log("USER:", question);

    console.log();

    console.log("ROBOT:", answer);

    console.log("[AGENT] Audio ready:", Boolean(result.audio));

    console.log(
      "[AGENT] Total processing:",
      result.timings.totalProcessingMs,
      "ms",
    );

    console.log("====================================");

    return result;
  } catch (error) {
    console.error("[AGENT] Processing failed:", error.message);

    const errorResponse = {
      success: false,

      recordingId,

      deviceId,

      status: "error",

      question,

      answer,

      audio: null,

      message: error.message,

      createdAt: new Date().toISOString(),
    };

    updateAgentState(deviceId, errorResponse);

    await fs
      .writeFile(
        path.join(directory, "agent-error.json"),

        JSON.stringify(errorResponse, null, 2),

        "utf8",
      )
      .catch(console.error);

    return errorResponse;
  }
}
