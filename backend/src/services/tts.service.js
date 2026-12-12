import fs from "node:fs/promises";
import path from "node:path";

// ==========================================
// 1. CONFIGURATION
// ==========================================

const RECORDINGS_DIR = path.resolve("recordings");

function getConfig() {
  return {
    enabled: process.env.TTS_ENABLED !== "false",

    engineURL: (process.env.TTS_ENGINE_URL || "http://127.0.0.1:5008").replace(
      /\/+$/,
      "",
    ),

    timeout: Number(process.env.TTS_TIMEOUT_MS || 60000),

    sampleRate: Number(process.env.TTS_SAMPLE_RATE || 16000),

    channels: Number(process.env.TTS_CHANNELS || 1),

    bitsPerSample: Number(process.env.TTS_BITS_PER_SAMPLE || 16),

    maxAudioBytes: Number(process.env.TTS_MAX_AUDIO_BYTES || 2000000),
  };
}

// ==========================================
// 2. RECORDING DIRECTORY
// ==========================================

export function getTTSDirectory(recordingId) {
  const uuidPattern =
    /^[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}$/i;

  if (!uuidPattern.test(recordingId)) {
    throw new Error("Invalid recording ID");
  }

  return path.join(RECORDINGS_DIR, recordingId);
}

// ==========================================
// 3. TTS HEALTH CHECK
// ==========================================

export async function checkTTSHealth() {
  const config = getConfig();

  try {
    const response = await fetch(`${config.engineURL}/api/tts/health`, {
      signal: AbortSignal.timeout(3000),
    });

    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }

    const data = await response.json();

    return {
      ...data,
      available: true,
    };
  } catch (error) {
    return {
      available: false,
      message: error.message,
    };
  }
}

// ==========================================
// 4. GENERATE WAV HEADER
// ==========================================

function createWavBuffer(pcm, sampleRate, channels, bitsPerSample) {
  const header = Buffer.alloc(44);

  const blockAlign = (channels * bitsPerSample) / 8;

  const byteRate = sampleRate * blockAlign;

  header.write("RIFF", 0);
  header.writeUInt32LE(36 + pcm.length, 4);

  header.write("WAVE", 8);
  header.write("fmt ", 12);

  header.writeUInt32LE(16, 16);
  header.writeUInt16LE(1, 20);

  header.writeUInt16LE(channels, 22);
  header.writeUInt32LE(sampleRate, 24);
  header.writeUInt32LE(byteRate, 28);

  header.writeUInt16LE(blockAlign, 32);
  header.writeUInt16LE(bitsPerSample, 34);

  header.write("data", 36);
  header.writeUInt32LE(pcm.length, 40);

  return Buffer.concat([header, pcm]);
}

// ==========================================
// 5. GENERATE SPEECH
// ==========================================

export async function generateTTS({ recordingId, text }) {
  const config = getConfig();

  if (!config.enabled) {
    return {
      success: true,
      enabled: false,
      status: "disabled",
    };
  }

  const cleanedText = String(text || "").trim();

  if (!cleanedText) {
    throw new Error("TTS text is empty");
  }

  if (cleanedText.length > 500) {
    throw new Error("TTS text is too long");
  }

  const directory = getTTSDirectory(recordingId);

  const startedAt = Date.now();

  console.log();
  console.log("[TTS] Generating audio");

  console.log("[TTS] Recording:", recordingId);

  console.log("[TTS] Text:", cleanedText);

  // ========================================
  // REQUEST PYTHON SPEECH ENGINE
  // ========================================

  const response = await fetch(`${config.engineURL}/api/tts/generate`, {
    method: "POST",

    headers: {
      "Content-Type": "application/json",
    },

    body: JSON.stringify({
      text: cleanedText,
      format: "pcm",
    }),

    signal: AbortSignal.timeout(config.timeout),
  });

  if (!response.ok) {
    const message = await response.text();

    throw new Error(`TTS HTTP ${response.status}: ${message}`);
  }

  // ========================================
  // VALIDATE AUDIO FORMAT
  // ========================================

  const sampleRate = Number(response.headers.get("x-sample-rate"));

  const channels = Number(response.headers.get("x-channels"));

  const bitsPerSample = Number(response.headers.get("x-bits-per-sample"));

  if (
    sampleRate !== config.sampleRate ||
    channels !== config.channels ||
    bitsPerSample !== config.bitsPerSample
  ) {
    throw new Error("Unsupported TTS audio format");
  }

  const contentLength = Number(response.headers.get("content-length"));

  if (contentLength > config.maxAudioBytes) {
    await response.body?.cancel();

    throw new Error("TTS audio exceeds maximum size");
  }

  // ========================================
  // READ PCM WITH SIZE LIMIT
  // ========================================

  if (!response.body) {
    throw new Error("Missing TTS response body");
  }

  const reader = response.body.getReader();

  const chunks = [];

  let totalBytes = 0;

  try {
    while (true) {
      const { done, value } = await reader.read();

      if (done) break;

      totalBytes += value.byteLength;

      if (totalBytes > config.maxAudioBytes) {
        await reader.cancel();

        throw new Error("TTS audio exceeds maximum size");
      }

      chunks.push(Buffer.from(value));
    }
  } finally {
    reader.releaseLock();
  }

  const pcm = Buffer.concat(chunks, totalBytes);

  if (pcm.length === 0) {
    throw new Error("TTS audio is empty");
  }

  const blockAlign = (channels * bitsPerSample) / 8;

  if (pcm.length % blockAlign !== 0) {
    throw new Error("Invalid PCM frame size");
  }

  // ========================================
  // CREATE WAV FOR DEBUGGING
  // ========================================

  const wav = createWavBuffer(pcm, sampleRate, channels, bitsPerSample);

  // ========================================
  // SAVE AUDIO
  // ========================================

  await fs.writeFile(path.join(directory, "response.pcm"), pcm);

  await fs.writeFile(path.join(directory, "response.wav"), wav);

  // ========================================
  // AUDIO METADATA
  // ========================================

  const bytesPerSecond = sampleRate * blockAlign;

  const audioDurationMs = Math.round((pcm.length / bytesPerSecond) * 1000);

  const metadata = {
    success: true,

    enabled: true,

    status: "ready",

    recordingId,

    text: cleanedText,

    format: "pcm_s16le",

    sampleRate,

    channels,

    bitsPerSample,

    audioBytes: pcm.length,

    audioDurationMs,

    processingTimeMs: Date.now() - startedAt,

    audioURL: `/api/agent/audio/${recordingId}`,

    createdAt: new Date().toISOString(),
  };

  // Save metadata after both audio files
  // have been successfully written.

  await fs.writeFile(
    path.join(directory, "tts.json"),

    JSON.stringify(metadata, null, 2),

    "utf8",
  );

  console.log("[TTS] Audio ready");

  console.log("[TTS] Audio bytes:", metadata.audioBytes);

  console.log("[TTS] Audio duration:", metadata.audioDurationMs, "ms");

  console.log("[TTS] Processing time:", metadata.processingTimeMs, "ms");

  return metadata;
}
