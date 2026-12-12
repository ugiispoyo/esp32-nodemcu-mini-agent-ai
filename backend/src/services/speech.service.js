import fs from "node:fs/promises";
import path from "node:path";
import { processAgent } from "./agent.service.js";

// ==========================================
// 1. CONFIGURATION
// ==========================================

const RECORDINGS_DIR = path.resolve("recordings");

function getConfig() {
  return {
    enabled: process.env.SPEECH_ENABLED !== "false",

    engineURL: process.env.SPEECH_ENGINE_URL || "http://127.0.0.1:5008",

    timeout: Number(process.env.SPEECH_ENGINE_TIMEOUT_MS || 180000),

    maxPendingJobs: Number(process.env.SPEECH_MAX_PENDING_JOBS || 5),
  };
}

// ==========================================
// 2. QUEUE STATE
// ==========================================

let processingQueue = Promise.resolve();

let pendingJobs = 0;
let completedJobs = 0;
let rejectedJobs = 0;
let failedJobs = 0;

let activeRecordingId = null;

// ==========================================
// 3. GET RECORDING DIRECTORY
// ==========================================

function getRecordingDirectory(recordingId) {
  const uuidPattern =
    /^[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}$/i;

  if (!uuidPattern.test(recordingId)) {
    throw new Error("Invalid recording ID");
  }

  return path.join(RECORDINGS_DIR, recordingId);
}

// ==========================================
// 4. SAVE JSON
// ==========================================

async function saveJSON(directory, filename, data) {
  await fs.writeFile(
    path.join(directory, filename),
    JSON.stringify(data, null, 2),
    "utf8",
  );
}

// ==========================================
// 5. UPDATE SPEECH STATUS
// ==========================================

async function updateStatus(recordingId, status, additionalData = {}) {
  const directory = getRecordingDirectory(recordingId);

  await saveJSON(directory, "speech-status.json", {
    recordingId,
    status,
    ...additionalData,
    updatedAt: new Date().toISOString(),
  });
}

// ==========================================
// 6. SPEECH ENGINE HEALTH CHECK
// ==========================================

export async function checkSpeechEngine() {
  const config = getConfig();

  try {
    const response = await fetch(`${config.engineURL}/health`, {
      signal: AbortSignal.timeout(3000),
    });

    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }

    const data = await response.json();

    return {
      available: true,
      url: config.engineURL,
      engine: data,
    };
  } catch (error) {
    return {
      available: false,
      url: config.engineURL,
      message: error.message,
    };
  }
}

// ==========================================
// 7. PROCESS SPEECH
// ==========================================

export async function processSpeech(recordingId) {
  const config = getConfig();

  const directory = getRecordingDirectory(recordingId);

  const audioPath = path.join(directory, "recording.wav");

  const startedAt = Date.now();

  console.log("[SPEECH] Processing recording:", recordingId);

  await updateStatus(recordingId, "processing");

  // ========================================
  // READ AUDIO
  // ========================================

  const audio = await fs.readFile(audioPath);

  if (audio.length <= 44) {
    throw new Error("Audio file is empty");
  }

  console.log("[SPEECH] Audio bytes:", audio.length);

  // ========================================
  // CREATE MULTIPART REQUEST
  // ========================================

  const formData = new FormData();

  formData.append(
    "file",

    new Blob([audio], {
      type: "audio/wav",
    }),

    "recording.wav",
  );

  // ========================================
  // SEND TO PYTHON
  // ========================================

  const response = await fetch(
    `${config.engineURL}/api/speech/process`,

    {
      method: "POST",

      body: formData,

      signal: AbortSignal.timeout(config.timeout),
    },
  );

  // ========================================
  // HANDLE HTTP ERROR
  // ========================================

  if (!response.ok) {
    const errorBody = await response.text();

    throw new Error(`Speech Engine HTTP ${response.status}: ${errorBody}`);
  }

  const result = await response.json();

  if (result.success !== true || typeof result.accepted !== "boolean") {
    throw new Error("Invalid Speech Engine response");
  }

  // ========================================
  // PROCESS RESULT
  // ========================================

  const processingTimeMs = Date.now() - startedAt;

  const transcription = {
    ...result,

    recordingId,

    totalProcessingTimeMs: processingTimeMs,

    createdAt: new Date().toISOString(),
  };

  await saveJSON(directory, "transcription.json", transcription);

  // ========================================
  // REJECT NON-SPEECH AUDIO
  // ========================================

  if (!result.accepted) {
    rejectedJobs++;

    console.log("[VAD] Recording rejected:", result.reason);

    console.log(
      "[VAD] Speech duration:",
      result.vad?.speechDurationMs || 0,
      "ms",
    );

    await updateStatus(recordingId, "rejected", {
      reason: result.reason,
      processingTimeMs,
    });

    return transcription;
  }

  // ========================================
  // VALIDATE TRANSCRIPTION
  // ========================================

  const text = String(result.text || "").trim();

  if (!text) {
    throw new Error("Empty transcription");
  }

  // ========================================
  // SAVE TRANSCRIPTION TEXT
  // ========================================

  await fs.writeFile(
    path.join(directory, "transcription.txt"),

    text,

    "utf8",
  );

  await updateStatus(recordingId, "completed", {
    text,
    processingTimeMs,
  });

  completedJobs++;

  // ========================================
  // LOG TRANSCRIPTION
  // ========================================

  console.log();
  console.log("=================================");

  console.log("[WHISPER] TRANSCRIPTION");

  console.log("Recording ID:", recordingId);

  console.log("Language:", result.transcription?.language || "id");

  console.log("Speech duration:", result.vad?.speechDurationMs, "ms");

  console.log("Processing time:", processingTimeMs, "ms");

  console.log();

  console.log("USER:", text);

  console.log("=================================");

  console.log();

  return transcription;
}

// ==========================================
// 8. PROCESSING QUEUE
// ==========================================

export function enqueueSpeech(recordingId) {
  const config = getConfig();

  if (!config.enabled) {
    return {
      queued: false,
      reason: "speech_disabled",
    };
  }

  if (pendingJobs >= config.maxPendingJobs) {
    console.warn("[SPEECH] Queue is full");

    return {
      queued: false,
      reason: "queue_full",
    };
  }

  pendingJobs++;

  console.log("[SPEECH] Job queued:", recordingId);

  console.log("[SPEECH] Pending jobs:", pendingJobs);

  processingQueue = processingQueue

    .then(async () => {
      activeRecordingId = recordingId;

      // ====================================
      // STEP 1: SPEECH TO TEXT
      // ====================================

      const transcription = await processSpeech(recordingId);

      if (!transcription.accepted) {
        console.log("[AGENT] Ignored non-speech audio");

        return;
      }

      // ====================================
      // STEP 2: GET DEVICE ID
      // ====================================

      const directory = getRecordingDirectory(recordingId);

      const metadata = JSON.parse(
        await fs.readFile(
          path.join(directory, "metadata.json"),

          "utf8",
        ),
      );

      // ====================================
      // STEP 3: GENERATE GPT RESPONSE
      // ====================================

      await processAgent({
        recordingId,

        deviceId: metadata.deviceId || "mini-ai-001",

        transcription,
      });
    })

    .catch(async (error) => {
      failedJobs++;

      console.error("[SPEECH] Processing failed:", error.message);

      try {
        await updateStatus(recordingId, "failed", {
          message: error.message,
        });
      } catch (saveError) {
        console.error("[SPEECH] Cannot save error:", saveError.message);
      }
    })

    .finally(() => {
      pendingJobs--;

      activeRecordingId = null;

      console.log("[SPEECH] Remaining jobs:", pendingJobs);
    });

  return {
    queued: true,
    reason: null,
  };
}

// ==========================================
// 9. QUEUE STATUS
// ==========================================

export function getSpeechQueueStatus() {
  return {
    pendingJobs,
    completedJobs,
    rejectedJobs,
    failedJobs,
    activeRecordingId,

    isProcessing: activeRecordingId !== null,
  };
}
