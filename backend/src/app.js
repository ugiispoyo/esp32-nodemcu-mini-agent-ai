import Fastify from "fastify";
import dotenv from "dotenv";

import healthRoutes from "./routes/health.js";
import audioRoutes from "./routes/audio.js";
import audioUDPRoutes from "./routes/audio-udp.js";
import agentRoutes from "./routes/agent.js";

import { startUDPReceiver } from "./services/udp.service.js";

dotenv.config();

const app = Fastify({
  logger: true,
  bodyLimit: Number(process.env.MAX_AUDIO_BYTES || 1500000),
  requestTimeout: 30000,
});

if (!process.env.DEVICE_TOKEN) {
  throw new Error("DEVICE_TOKEN is required");
}

// Support binary audio data
app.addContentTypeParser(
  "application/octet-stream",
  { parseAs: "buffer" },
  (request, body, done) => {
    done(null, body);
  },
);

app.register(healthRoutes, {
  prefix: "/api",
});

app.register(audioRoutes, {
  prefix: "/api/audio",
});

app.register(agentRoutes, {
  prefix: "/api/agent",
});

app.setErrorHandler((error, request, reply) => {
  request.log.error(error);

  return reply.code(error.statusCode || 500).send({
    success: false,
    message: error.statusCode < 500 ? error.message : "Internal server error",
  });
});

app.register(audioUDPRoutes, {
  prefix: "/api/audio/udp",
});

try {
  await startUDPReceiver();

  await app.listen({
    port: Number(process.env.PORT || 5005),

    host: process.env.HOST || "0.0.0.0",
  });

  console.log("Mini AI Agent Backend Ready");
} catch (error) {
  app.log.error(error);

  process.exit(1);
}
