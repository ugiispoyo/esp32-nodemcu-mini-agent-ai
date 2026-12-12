import fs from "node:fs/promises";
import { createReadStream } from "node:fs";
import path from "node:path";

import { getAgentState, getRecordingState } from "../services/agent.service.js";

import { generateAIResponse } from "../services/gpt.service.js";

import {
  getMemoryStatus,
  clearConversation,
} from "../services/memory.service.js";

import { checkOllamaHealth } from "../services/ollama.service.js";

import { checkTTSHealth, getTTSDirectory } from "../services/tts.service.js";

export default async function agentRoutes(app) {
  // ========================================
  // 1. AUTHENTICATION
  // ========================================

  app.addHook("onRequest", async (request, reply) => {
    const token = request.headers["x-device-token"];

    if (!token || token !== process.env.DEVICE_TOKEN) {
      return reply.code(401).send({
        success: false,
        message: "Unauthorized device",
      });
    }
  });

  function getDeviceId(request) {
    return String(request.headers["x-device-id"] || "mini-ai-001");
  }

  // ========================================
  // 2. AGENT STATUS
  // ========================================

  app.get("/status", async (request) => {
    return {
      success: true,

      ...getAgentState(getDeviceId(request)),
    };
  });

  // ========================================
  // 3. LATEST RESPONSE
  // ========================================

  app.get("/response", async (request) => {
    return {
      success: true,

      ...getAgentState(getDeviceId(request)),
    };
  });

  // ========================================
  // 4. SPECIFIC RECORDING RESPONSE
  // ========================================

  app.get(
    "/response/:recordingId",

    async (request, reply) => {
      const state = getRecordingState(
        getDeviceId(request),

        request.params.recordingId,
      );

      if (!state) {
        return reply.code(404).send({
          success: false,

          message: "Recording not found",
        });
      }

      return {
        success: true,
        ...state,
      };
    },
  );

  // ========================================
  // 5. TTS HEALTH CHECK
  // ========================================

  app.get(
    "/tts/health",

    async (request, reply) => {
      const health = await checkTTSHealth();

      const ready = Boolean(
        health.available && health.enabled && health.modelAvailable,
      );

      return reply

        .code(ready ? 200 : 503)

        .send({
          ...health,
          success: ready,
        });
    },
  );

  // ========================================
  // 6. STREAM AUDIO
  // ========================================

  app.get(
    "/audio/:recordingId",

    async (request, reply) => {
      const recordingId = request.params.recordingId;

      let directory;

      try {
        directory = getTTSDirectory(recordingId);
      } catch {
        return reply.code(400).send({
          success: false,
          message: "Invalid recording ID",
        });
      }

      try {
        // Verify that this recording
        // belongs to the requesting device.

        const recordingMetadata = JSON.parse(
          await fs.readFile(
            path.join(directory, "metadata.json"),

            "utf8",
          ),
        );

        if (recordingMetadata.deviceId !== getDeviceId(request)) {
          return reply.code(403).send({
            success: false,
            message: "Access denied",
          });
        }

        // ==================================
        // AUDIO METADATA
        // ==================================

        const ttsMetadata = JSON.parse(
          await fs.readFile(
            path.join(directory, "tts.json"),

            "utf8",
          ),
        );

        const filePath = path.join(directory, "response.pcm");

        const stats = await fs.stat(filePath);

        if (stats.size === 0 || stats.size !== ttsMetadata.audioBytes) {
          return reply.code(500).send({
            success: false,

            message: "Invalid audio file",
          });
        }

        console.log("[STREAM] Playing recording:", recordingId);

        console.log("[STREAM] Audio size:", stats.size);

        // ==================================
        // STREAM HEADERS
        // ==================================

        reply.header("Content-Type", "application/octet-stream");

        reply.header("Content-Length", stats.size);

        reply.header("Cache-Control", "no-store");

        reply.header("X-Sample-Rate", ttsMetadata.sampleRate);

        reply.header("X-Channels", ttsMetadata.channels);

        reply.header("X-Bits-Per-Sample", ttsMetadata.bitsPerSample);

        reply.header("X-Audio-Duration-Ms", ttsMetadata.audioDurationMs);

        // ==================================
        // STREAM FILE
        // ==================================

        const stream = createReadStream(filePath, {
          highWaterMark: 4096,
        });

        reply.raw.once("close", () => {
          stream.destroy();
        });

        return reply.send(stream);
      } catch (error) {
        if (error.code === "ENOENT") {
          return reply.code(404).send({
            success: false,

            message: "Audio is not ready",
          });
        }

        console.error("[STREAM] Failed:", error.message);

        return reply.code(500).send({
          success: false,

          message: "Audio streaming failed",
        });
      }
    },
  );

  // ========================================
  // 7. CONVERSATION MEMORY
  // ========================================

  app.get("/memory", async (request) => {
    return {
      success: true,

      ...getMemoryStatus(getDeviceId(request)),
    };
  });

  app.delete("/memory", async (request) => {
    return {
      success: true,

      ...clearConversation(getDeviceId(request)),
    };
  });

  // ========================================
  // 8. AI PROVIDER HEALTH
  // ========================================

  app.get(
    "/health",

    async (request, reply) => {
      const provider = (process.env.AI_PROVIDER || "ollama").toLowerCase();

      if (provider === "ollama") {
        const health = await checkOllamaHealth();

        const ready = health.available && health.modelAvailable;

        return reply

          .code(ready ? 200 : 503)

          .send({
            success: ready,
            ...health,
          });
      }

      if (provider === "openai") {
        const configured = Boolean(process.env.OPENAI_API_KEY);

        return reply

          .code(configured ? 200 : 503)

          .send({
            success: configured,

            provider: "openai",

            model: process.env.OPENAI_MODEL,

            configured,
          });
      }

      return reply.code(400).send({
        success: false,

        message: "Unsupported AI provider",
      });
    },
  );

  // ========================================
  // 9. DIRECT AI TEST
  // ========================================

  app.post("/test", async (request, reply) => {
    try {
      const question = String(request.body?.question || "").trim();

      if (!question || question.length > 2000) {
        return reply.code(400).send({
          success: false,

          message: "Invalid question",
        });
      }

      return await generateAIResponse({
        deviceId: getDeviceId(request),

        question,
      });
    } catch (error) {
      console.error("[AI TEST] Failed:", error.message);

      return reply.code(500).send({
        success: false,

        message: "AI processing failed",
      });
    }
  });
}
