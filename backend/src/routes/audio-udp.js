import {
  startUDPSession,
  finishUDPSession,
  abortUDPSession,
} from "../services/udp.service.js";

import {
  enqueueSpeech,
  checkSpeechEngine,
  getSpeechQueueStatus,
} from "../services/speech.service.js";

// ==========================================
// UDP AUDIO ROUTES
// ==========================================

export default async function audioUDPRoutes(app) {
  // ========================================
  // 1. AUTHENTICATION
  // ========================================

  app.addHook(
    "onRequest",

    async (request, reply) => {
      const token = request.headers["x-device-token"];

      if (!token || token !== process.env.DEVICE_TOKEN) {
        return reply.code(401).send({
          success: false,
          message: "Unauthorized device",
        });
      }
    },
  );

  // ========================================
  // 2. HELPERS
  // ========================================

  function getDeviceId(request) {
    return String(request.headers["x-device-id"] || "unknown");
  }

  function getSessionId(request) {
    return Number(request.headers["x-session-id"]);
  }

  // ========================================
  // 3. START RECORDING
  // ========================================

  app.post(
    "/start",

    async (request, reply) => {
      const sessionId = startUDPSession(
        getDeviceId(request),

        request.socket.remoteAddress.replace(/^::ffff:/, ""),
      );

      return reply.type("text/plain").send(String(sessionId));
    },
  );

  // ========================================
  // 4. FINISH RECORDING
  // ========================================

  app.post(
    "/finish",

    async (request) => {
      // Finish UDP recording and save WAV
      const recording = await finishUDPSession({
        sessionId: getSessionId(request),

        deviceId: getDeviceId(request),

        totalPackets: Number(request.headers["x-total-packets"]),

        totalFrames: Number(request.headers["x-total-frames"]),

        durationMs: Number(request.headers["x-duration-ms"]),
      });

      // ====================================
      // SPEECH TO TEXT
      // ====================================

      const speechJob = enqueueSpeech(recording.id, recording.deviceId);

      // Do not await Whisper processing.
      // ESP8266 receives the response immediately
      // after the audio file has been saved.

      return {
        success: true,

        message: "Recording completed",

        recording,

        speechProcessing: {
          queued: speechJob.queued,

          status: speechJob.queued ? "pending" : "skipped",

          reason: speechJob.reason,
        },
      };
    },
  );

  // ========================================
  // 5. ABORT RECORDING
  // ========================================

  app.post(
    "/abort",

    async (request) => {
      abortUDPSession(getSessionId(request), getDeviceId(request));

      return {
        success: true,
      };
    },
  );

  // ========================================
  // 6. SPEECH ENGINE HEALTH
  // ========================================

  app.get(
    "/speech/health",

    async (request, reply) => {
      const health = await checkSpeechEngine();

      if (!health.available) {
        return reply.code(503).send({
          success: false,
          ...health,
        });
      }

      return {
        success: true,
        ...health,
      };
    },
  );

  // ========================================
  // 7. SPEECH QUEUE MONITORING
  // ========================================

  app.get(
    "/speech/queue",

    async () => {
      return {
        success: true,

        ...getSpeechQueueStatus(),
      };
    },
  );
}
