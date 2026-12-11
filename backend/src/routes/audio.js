
import {
  saveRecording,
} from '../services/audio.service.js';

import {
  startSession,
  appendChunk,
  finishSession,
  abortSession,
} from '../services/session.service.js';

export default async function audioRoutes(app) {

  // ========================================
  // AUTHENTICATION
  // ========================================

  app.addHook(
    'onRequest',
    async (request, reply) => {
      const token =
        request.headers['x-device-token'];

      if (
        !token ||
        token !== process.env.DEVICE_TOKEN
      ) {
        return reply.code(401).send({
          success: false,
          message: 'Unauthorized device',
        });
      }
    }
  );

  function getDeviceId(request) {
    return String(
      request.headers['x-device-id']
      || 'unknown'
    );
  }

  // ========================================
  // START SESSION
  // ========================================

  app.post('/start', async (request, reply) => {
    const sampleRate = Number(
      request.headers['x-sample-rate']
      || 16000
    );

    const bits = Number(
      request.headers['x-bits']
      || 24
    );

    if (
      sampleRate !== 16000 ||
      ![16, 24].includes(bits)
    ) {
      return reply.code(400).send({
        success: false,
        message: 'Invalid audio configuration',
      });
    }

    const session = await startSession({
      deviceId: getDeviceId(request),
      sampleRate,
      bits,
    });

    request.log.info(
      session,
      'Recording started'
    );

    // Plain text supaya ESP8266
    // tidak membutuhkan ArduinoJson.
    return reply
      .type('text/plain')
      .send(session.sessionId);
  });

  // ========================================
  // RECEIVE CHUNK
  // ========================================

  app.post('/chunk', async (request, reply) => {
    const sessionId = String(
      request.headers['x-session-id']
      || ''
    );

    const sequence = Number(
      request.headers['x-sequence']
    );

    if (
      !sessionId ||
      !Number.isInteger(sequence) ||
      sequence < 0
    ) {
      return reply.code(400).send({
        success: false,
        message: 'Invalid chunk metadata',
      });
    }

    const result = await appendChunk({
      sessionId,
      deviceId: getDeviceId(request),
      sequence,
      audio: request.body,
    });

    return {
      success: true,
      ...result,
    };
  });

  // ========================================
  // FINISH SESSION
  // ========================================

  app.post('/finish', async (request, reply) => {
    const sessionId = String(
      request.headers['x-session-id']
      || ''
    );

    const durationMs = Number(
      request.headers['x-duration-ms']
    );

    const expectedChunks = Number(
      request.headers['x-total-chunks']
    );

    const recording = await finishSession({
      sessionId,
      deviceId: getDeviceId(request),
      durationMs,
      expectedChunks,
    });

    request.log.info(
      recording,
      'Recording finished'
    );

    return {
      success: true,
      message: 'Recording completed',
      recording,
    };
  });

  // ========================================
  // ABORT SESSION
  // ========================================

  app.post('/abort', async (request) => {
    const result = await abortSession({
      sessionId: String(
        request.headers['x-session-id']
        || ''
      ),
      deviceId: getDeviceId(request),
    });

    return {
      success: true,
      ...result,
    };
  });

  // ========================================
  // LEGACY AUDIO UPLOAD
  // ========================================

  app.post('/upload', async (request, reply) => {
    const audio = request.body;

    if (
      !Buffer.isBuffer(audio) ||
      audio.length === 0 ||
      audio.length % 4 !== 0
    ) {
      return reply.code(400).send({
        success: false,
        message: 'Invalid audio data',
      });
    }

    const metadata = {
      deviceId: getDeviceId(request),

      sampleRate: Number(
        request.headers['x-sample-rate']
        || 16000
      ),

      bits: Number(
        request.headers['x-bits']
        || 24
      ),

      durationMs: Number(
        request.headers['x-duration-ms']
        || 5000
      ),
    };

    if (
      !Number.isFinite(metadata.durationMs) ||
      metadata.durationMs < 1 ||
      metadata.durationMs > 10000 ||
      metadata.sampleRate !== 16000 ||
      ![16, 24].includes(metadata.bits)
    ) {
      return reply.code(400).send({
        success: false,
        message: 'Invalid audio metadata',
      });
    }

    const recording = await saveRecording(
      audio,
      metadata
    );

    return {
      success: true,
      message: 'Audio received',
      recording,
    };
  });
}
