import { getAgentState } from "../services/agent.service.js";

import { generateAIResponse } from "../services/gpt.service.js";

import {
  getMemoryStatus,
  clearConversation,
} from "../services/memory.service.js";

export default async function agentRoutes(app) {
  // ========================================
  // AUTHENTICATION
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
  // GET AGENT STATUS
  // ========================================

  app.get("/status", async (request) => {
    const deviceId = getDeviceId(request);

    return {
      success: true,

      ...getAgentState(deviceId),
    };
  });

  // ========================================
  // GET LATEST RESPONSE
  // ========================================

  app.get("/response", async (request) => {
    const deviceId = getDeviceId(request);

    const state = getAgentState(deviceId);

    return {
      success: true,

      deviceId,

      status: state.status,

      recordingId: state.recordingId || null,

      question: state.question || null,

      answer: state.answer || null,

      updatedAt: state.updatedAt || null,
    };
  });

  // ========================================
  // GET CONVERSATION MEMORY
  // ========================================

  app.get("/memory", async (request) => {
    const deviceId = getDeviceId(request);

    return {
      success: true,

      ...getMemoryStatus(deviceId),
    };
  });

  // ========================================
  // CLEAR CONVERSATION MEMORY
  // ========================================

  app.delete("/memory", async (request) => {
    const deviceId = getDeviceId(request);

    return {
      success: true,

      ...clearConversation(deviceId),
    };
  });

  // ========================================
  // DIRECT GPT TEST
  // ========================================

  // Used only for testing GPT independently.

  app.post("/test", async (request, reply) => {
    const question = String(request.body?.question || "").trim();

    if (!question || question.length > 2000) {
      return reply.code(400).send({
        success: false,

        message: "Invalid question",
      });
    }

    const result = await generateAIResponse({
      deviceId: getDeviceId(request),

      question,
    });

    return result;
  });
}
