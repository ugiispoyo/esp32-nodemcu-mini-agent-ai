import dgram from "node:dgram";
import fs from "node:fs/promises";
import path from "node:path";
import { randomBytes, randomUUID } from "node:crypto";

const SAMPLE_RATE = 16000;

const FRAMES_PER_PACKET = 256;

const HEADER_SIZE = 12;

const MAX_PACKETS = 1500;

const MAX_SESSIONS = 5;

const SESSION_TTL = 120000;

const sessions = new Map();

let socket;

// ==========================================
// ERROR HELPER
// ==========================================

function createError(message, statusCode = 400) {
  return Object.assign(new Error(message), { statusCode });
}

// ==========================================
// START UDP RECEIVER
// ==========================================

export async function startUDPReceiver() {
  socket = dgram.createSocket("udp4");

  socket.on("message", handlePacket);

  await new Promise((resolve, reject) => {
    socket.once("error", reject);

    socket.bind(
      Number(process.env.UDP_PORT || 5006),
      process.env.UDP_HOST || "0.0.0.0",
      () => {
        socket.removeListener("error", reject);

        resolve();
      },
    );
  });

  socket.on("error", (error) => {
    console.error("[UDP] Error:", error);
  });

  socket.setRecvBufferSize(1024 * 1024);

  console.log("[UDP] Receiver ready:", socket.address());
}

// ==========================================
// START RECORDING SESSION
// ==========================================

export function startUDPSession(deviceId, address) {
  if (sessions.size >= MAX_SESSIONS) {
    throw createError("Too many active sessions", 429);
  }

  let sessionId;

  do {
    sessionId = randomBytes(4).readUInt32LE();
  } while (sessionId === 0 || sessions.has(sessionId));

  sessions.set(sessionId, {
    sessionId,
    deviceId,
    address,

    packets: new Map(),

    receivedBytes: 0,

    duplicates: 0,

    finishing: false,

    startedAt: Date.now(),
    updatedAt: Date.now(),
  });

  console.log("[UDP] Session started:", sessionId);

  return sessionId;
}

// ==========================================
// RECEIVE UDP PACKET
// ==========================================

function handlePacket(message, remote) {
  if (message.length < HEADER_SIZE) {
    return;
  }

  const sessionId = message.readUInt32LE(0);

  const sequence = message.readUInt32LE(4);

  const frames = message.readUInt16LE(8);

  const session = sessions.get(sessionId);

  if (!session) {
    return;
  }

  if (remote.address !== session.address) {
    return;
  }

  if (sequence >= MAX_PACKETS || frames === 0 || frames > FRAMES_PER_PACKET) {
    return;
  }

  // Two int16 candidates per frame:
  // candidate A + candidate B
  const expectedLength = HEADER_SIZE + frames * 4;

  if (message.length !== expectedLength) {
    return;
  }

  if (session.packets.has(sequence)) {
    session.duplicates++;
    return;
  }

  const audio = Buffer.from(message.subarray(HEADER_SIZE));

  session.packets.set(sequence, audio);

  session.receivedBytes += audio.length;

  session.updatedAt = Date.now();
}

// ==========================================
// CREATE MONO WAV
// ==========================================

function createWav(samples) {
  const dataSize = samples.length * 2;

  const buffer = Buffer.alloc(44 + dataSize);

  buffer.write("RIFF", 0);
  buffer.writeUInt32LE(36 + dataSize, 4);
  buffer.write("WAVE", 8);

  buffer.write("fmt ", 12);
  buffer.writeUInt32LE(16, 16);

  // PCM
  buffer.writeUInt16LE(1, 20);

  // Mono
  buffer.writeUInt16LE(1, 22);

  buffer.writeUInt32LE(SAMPLE_RATE, 24);

  buffer.writeUInt32LE(SAMPLE_RATE * 2, 28);

  buffer.writeUInt16LE(2, 32);
  buffer.writeUInt16LE(16, 34);

  buffer.write("data", 36);
  buffer.writeUInt32LE(dataSize, 40);

  for (let i = 0; i < samples.length; i++) {
    buffer.writeInt16LE(samples[i], 44 + i * 2);
  }

  return buffer;
}

// ==========================================
// AUDIO STATISTICS
// ==========================================

function analyze(samples) {
  let sum = 0;
  let squared = 0;
  let nonZero = 0;

  for (const sample of samples) {
    sum += sample;
    squared += sample * sample;

    if (sample !== 0) {
      nonZero++;
    }
  }

  const count = samples.length || 1;

  const mean = sum / count;

  const rms = Math.sqrt(Math.max(0, squared / count - mean * mean));

  return {
    rms,
    mean,
    nonZero,
    nonZeroPercent: (nonZero / count) * 100,
  };
}

// ==========================================
// NORMALIZE AUDIO
// ==========================================

function normalize(samples) {
  const stats = analyze(samples);

  let peak = 0;

  for (const sample of samples) {
    peak = Math.max(peak, Math.abs(sample - stats.mean));
  }

  if (peak === 0) {
    return samples;
  }

  const gain = Math.min(32, 28000 / peak);

  return Int16Array.from(samples, (sample) =>
    Math.max(-32768, Math.min(32767, Math.round((sample - stats.mean) * gain))),
  );
}

// ==========================================
// FINISH RECORDING
// ==========================================

export async function finishUDPSession({
  sessionId,
  deviceId,
  totalPackets,
  totalFrames,
  durationMs,
}) {
  const session = sessions.get(sessionId);

  if (!session) {
    throw createError("Session not found", 404);
  }

  if (session.deviceId !== deviceId) {
    throw createError("Invalid device", 403);
  }

  if (session.finishing) {
    throw createError("Already finishing", 409);
  }

  if (
    !Number.isInteger(totalPackets) ||
    totalPackets <= 0 ||
    totalPackets > MAX_PACKETS ||
    !Number.isInteger(totalFrames) ||
    totalFrames <= 0 ||
    Math.ceil(totalFrames / FRAMES_PER_PACKET) !== totalPackets ||
    !Number.isFinite(durationMs) ||
    durationMs < 1 ||
    durationMs > 30000
  ) {
    throw createError("Invalid recording metadata");
  }

  session.finishing = true;

  try {
    // Allow late UDP packets to arrive.
    await new Promise((resolve) => setTimeout(resolve, 300));

    const channelA = new Int16Array(totalFrames);

    const channelB = new Int16Array(totalFrames);

    let missingPackets = 0;
    let missingFrames = 0;

    for (let sequence = 0; sequence < totalPackets; sequence++) {
      const packet = session.packets.get(sequence);

      const offset = sequence * FRAMES_PER_PACKET;

      const expectedFrames = Math.min(FRAMES_PER_PACKET, totalFrames - offset);

      if (!packet) {
        missingPackets++;

        missingFrames += expectedFrames;

        // Int16Array already contains zeroes.
        continue;
      }

      const frames = Math.min(packet.length / 4, expectedFrames);

      for (let i = 0; i < frames; i++) {
        channelA[offset + i] = packet.readInt16LE(i * 4);

        channelB[offset + i] = packet.readInt16LE(i * 4 + 2);
      }

      missingFrames += expectedFrames - frames;
    }

    if (missingFrames === totalFrames) {
      throw createError("No UDP audio received");
    }

    const statsA = analyze(channelA);

    const statsB = analyze(channelB);

    // Select an initial candidate.
    // Both channels remain available for validation.
    const selectedChannel = statsA.nonZero > statsB.nonZero ? "A" : "B";

    const selected = selectedChannel === "A" ? channelA : channelB;

    const id = randomUUID();

    const directory = path.resolve("recordings", id);

    await fs.mkdir(directory, {
      recursive: true,
    });

    await Promise.all([
      fs.writeFile(
        path.join(directory, "recording.wav"),
        createWav(normalize(selected)),
      ),

      fs.writeFile(
        path.join(directory, "channel-a.wav"),
        createWav(normalize(channelA)),
      ),

      fs.writeFile(
        path.join(directory, "channel-b.wav"),
        createWav(normalize(channelB)),
      ),
    ]);

    const captureRate = totalFrames / (durationMs / 1000);

    const metadata = {
      id,

      deviceId,

      transport: "UDP",

      sampleRate: SAMPLE_RATE,

      selectedChannel,

      durationMs,

      audioDurationMs: (totalFrames / SAMPLE_RATE) * 1000,

      captureRate,

      totalFrames,

      expectedPackets: totalPackets,

      missingPackets,

      missingFrames,

      receivedPackets: totalPackets - missingPackets,

      packetLossPercent: (missingPackets / totalPackets) * 100,

      frameLossPercent: (missingFrames / totalFrames) * 100,

      receivedBytes: session.receivedBytes,

      duplicates: session.duplicates,

      channelA: statsA,

      channelB: statsB,

      createdAt: new Date().toISOString(),
    };

    await fs.writeFile(
      path.join(directory, "metadata.json"),
      JSON.stringify(metadata, null, 2),
    );

    console.log("[UDP] Recording completed:", metadata);

    return metadata;
  } finally {
    sessions.delete(sessionId);
  }
}

// ==========================================
// ABORT SESSION
// ==========================================

export function abortUDPSession(sessionId, deviceId) {
  const session = sessions.get(sessionId);

  if (session && session.deviceId === deviceId) {
    sessions.delete(sessionId);
  }
}

// ==========================================
// CLEANUP
// ==========================================

setInterval(() => {
  const now = Date.now();

  for (const [id, session] of sessions) {
    if (!session.finishing && now - session.updatedAt > SESSION_TTL) {
      sessions.delete(id);
    }
  }
}, 30000).unref();
