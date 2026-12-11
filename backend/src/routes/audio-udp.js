import {
  startUDPSession,
  finishUDPSession,
  abortUDPSession,
} from "../services/udp.service.js";

export default async function audioUDPRoutes(app) {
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
    return String(request.headers["x-device-id"] || "unknown");
  }

  function getSessionId(request) {
    return Number(request.headers["x-session-id"]);
  }

  // ========================================
  // START
  // ========================================

  app.post("/start", async (request, reply) => {
    const sessionId = startUDPSession(
      getDeviceId(request),
      request.socket.remoteAddress.replace(/^::ffff:/, ""),
    );

    return reply.type("text/plain").send(String(sessionId));
  });

  // ========================================
  // FINISH
  // ========================================

  app.post("/finish", async (request) => {
    const recording = await finishUDPSession({
      sessionId: getSessionId(request),

      deviceId: getDeviceId(request),

      totalPackets: Number(request.headers["x-total-packets"]),

      totalFrames: Number(request.headers["x-total-frames"]),

      durationMs: Number(request.headers["x-duration-ms"]),
    });

    return {
      success: true,
      recording,
    };
  });

  // ========================================
  // ABORT
  // ========================================

  app.post("/abort", async (request) => {
    abortUDPSession(getSessionId(request), getDeviceId(request));

    return {
      success: true,
    };
  });
}
