
import fs from 'node:fs/promises';
import path from 'node:path';
import { randomUUID } from 'node:crypto';

import { saveRecording } from './audio.service.js';

const TEMP_DIR = path.resolve(
  'recordings/.sessions'
);

const MAX_SESSION_BYTES = 2 * 1024 * 1024;

const MAX_CHUNK_BYTES = 16 * 1024;

const MAX_SESSIONS = 10;

const SESSION_TTL = 120000;

const sessions = new Map();

// ==========================================
// ERROR HELPER
// ==========================================

function createError(message, statusCode = 400) {
  const error = new Error(message);

  error.statusCode = statusCode;

  return error;
}

// ==========================================
// GET SESSION
// ==========================================

function getSession(sessionId, deviceId) {
  const session = sessions.get(sessionId);

  if (!session) {
    throw createError(
      'Recording session not found',
      404
    );
  }

  if (session.deviceId !== deviceId) {
    throw createError(
      'Invalid device',
      403
    );
  }

  if (session.busy) {
    throw createError(
      'Session is busy',
      409
    );
  }

  return session;
}

// ==========================================
// START RECORDING
// ==========================================

export async function startSession(metadata) {
  if (sessions.size >= MAX_SESSIONS) {
    throw createError(
      'Too many active sessions',
      429
    );
  }

  const id = randomUUID();

  const session = {
    id,
    deviceId: metadata.deviceId,
    sampleRate: metadata.sampleRate,
    bits: metadata.bits,

    bytes: 0,
    chunks: 0,
    nextSequence: 0,

    busy: true,

    startedAt: Date.now(),
    updatedAt: Date.now(),

    filePath: path.join(
      TEMP_DIR,
      `${id}.raw`
    ),
  };

  sessions.set(id, session);

  try {
    await fs.mkdir(TEMP_DIR, {
      recursive: true,
    });

    await fs.writeFile(
      session.filePath,
      Buffer.alloc(0)
    );
  } catch (error) {
    sessions.delete(id);
    throw error;
  } finally {
    session.busy = false;
  }

  return {
    sessionId: id,
    startedAt: session.startedAt,
  };
}

// ==========================================
// APPEND AUDIO CHUNK
// ==========================================

export async function appendChunk({
  sessionId,
  deviceId,
  sequence,
  audio,
}) {
  const session = getSession(
    sessionId,
    deviceId
  );

  if (!Buffer.isBuffer(audio)) {
    throw createError(
      'Invalid audio buffer'
    );
  }

  if (
    audio.length === 0 ||
    audio.length % 4 !== 0 ||
    audio.length > MAX_CHUNK_BYTES
  ) {
    throw createError(
      'Invalid chunk size'
    );
  }

  if (sequence !== session.nextSequence) {
    throw createError(
      `Expected sequence ${session.nextSequence}`,
      409
    );
  }

  if (
    session.bytes + audio.length >
    MAX_SESSION_BYTES
  ) {
    throw createError(
      'Recording too large',
      413
    );
  }

  session.busy = true;

  try {
    await fs.appendFile(
      session.filePath,
      audio
    );

    session.bytes += audio.length;

    session.chunks++;

    session.nextSequence++;

    session.updatedAt = Date.now();

    return {
      sessionId,
      sequence,
      chunks: session.chunks,
      bytes: session.bytes,
    };
  } finally {
    session.busy = false;
  }
}

// ==========================================
// FINISH RECORDING
// ==========================================

export async function finishSession({
  sessionId,
  deviceId,
  durationMs,
  expectedChunks,
}) {
  const session = getSession(
    sessionId,
    deviceId
  );

  if (session.chunks === 0) {
    throw createError(
      'No audio received'
    );
  }

  if (
    expectedChunks !== session.chunks
  ) {
    throw createError(
      'Incomplete recording',
      409
    );
  }

  if (
    !Number.isFinite(durationMs) ||
    durationMs < 1 ||
    durationMs > 30000
  ) {
    throw createError(
      'Invalid recording duration'
    );
  }

  session.busy = true;

  try {
    const rawAudio = await fs.readFile(
      session.filePath
    );

    const recording = await saveRecording(
      rawAudio,
      {
        deviceId: session.deviceId,
        sampleRate: session.sampleRate,
        bits: session.bits,
        durationMs,
      }
    );

    sessions.delete(sessionId);

    await fs.rm(session.filePath, {
      force: true,
    }).catch(console.error);

    return {
      ...recording,
      sessionId,
      chunks: session.chunks,
    };
  } finally {
    session.busy = false;
  }
}

// ==========================================
// ABORT RECORDING
// ==========================================

export async function abortSession({
  sessionId,
  deviceId,
}) {
  const session = getSession(
    sessionId,
    deviceId
  );

  session.busy = true;

  try {
    await fs.rm(session.filePath, {
      force: true,
    });

    sessions.delete(sessionId);
  } finally {
    session.busy = false;
  }

  return {
    sessionId,
    aborted: true,
  };
}

// ==========================================
// CLEANUP EXPIRED SESSIONS
// ==========================================

const cleanupTimer = setInterval(
  async () => {
    const now = Date.now();

    for (const [id, session] of sessions) {
      if (session.busy) continue;

      if (
        now - session.updatedAt >
        SESSION_TTL
      ) {
        session.busy = true;

        try {
          await fs.rm(session.filePath, {
            force: true,
          });

          sessions.delete(id);
        } catch (error) {
          console.error(error);
        } finally {
          session.busy = false;
        }
      }
    }
  },
  30000
);

cleanupTimer.unref();
