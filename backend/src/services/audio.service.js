import fs from "node:fs/promises";
import path from "node:path";
import { randomUUID } from "node:crypto";

const RECORDING_DIR = path.resolve("recordings");

function createWav(samples, sampleRate) {
  const dataSize = samples.length * 2;

  const buffer = Buffer.alloc(44 + dataSize);

  buffer.write("RIFF", 0);
  buffer.writeUInt32LE(36 + dataSize, 4);
  buffer.write("WAVE", 8);

  buffer.write("fmt ", 12);
  buffer.writeUInt32LE(16, 16);
  buffer.writeUInt16LE(1, 20);

  // Mono
  buffer.writeUInt16LE(1, 22);

  buffer.writeUInt32LE(sampleRate, 24);

  // Byte rate
  buffer.writeUInt32LE(sampleRate * 2, 28);

  buffer.writeUInt16LE(2, 32);
  buffer.writeUInt16LE(16, 34);

  buffer.write("data", 36);
  buffer.writeUInt32LE(dataSize, 40);

  for (let i = 0; i < samples.length; i++) {
    buffer.writeInt16LE(samples[i], 44 + i * 2);
  }

  return buffer;
}

export async function saveRecording(rawAudio, metadata) {
  await fs.mkdir(RECORDING_DIR, {
    recursive: true,
  });

  const id = randomUUID();

  const directory = path.join(RECORDING_DIR, id);

  await fs.mkdir(directory);

  const rawPath = path.join(directory, "recording.raw");

  await fs.writeFile(rawPath, rawAudio);

  const wordCount = Math.floor(rawAudio.length / 4);

  const high = new Int16Array(wordCount);
  const low = new Int16Array(wordCount);

  let nonZero = 0;

  for (let i = 0; i < wordCount; i++) {
    const offset = i * 4;

    low[i] = rawAudio.readInt16LE(offset);
    high[i] = rawAudio.readInt16LE(offset + 2);

    if (low[i] !== 0 || high[i] !== 0) {
      nonZero++;
    }
  }

  const estimatedRate = Math.max(
    1,
    Math.round(wordCount / (metadata.durationMs / 1000)),
  );

  const even = high.filter((_, index) => index % 2 === 0);

  const odd = high.filter((_, index) => index % 2 !== 0);

  const files = [
    {
      name: "recording.wav",
      samples: high,
      rate: estimatedRate,
    },
    {
      name: "recording-low.wav",
      samples: low,
      rate: estimatedRate,
    },
    {
      name: "recording-even.wav",
      samples: even,
      rate: Math.max(1, Math.round(estimatedRate / 2)),
    },
    {
      name: "recording-odd.wav",
      samples: odd,
      rate: Math.max(1, Math.round(estimatedRate / 2)),
    },
  ];

  for (const file of files) {
    const wav = createWav(file.samples, file.rate);

    await fs.writeFile(path.join(directory, file.name), wav);
  }

  const result = {
    id,
    deviceId: metadata.deviceId,
    targetSampleRate: metadata.sampleRate,
    estimatedWordRate: estimatedRate,
    bits: metadata.bits,
    durationMs: metadata.durationMs,
    bytes: rawAudio.length,
    words: wordCount,
    nonZeroWords: nonZero,
    createdAt: new Date().toISOString(),
  };

  await fs.writeFile(
    path.join(directory, "metadata.json"),
    JSON.stringify(result, null, 2),
  );

  return result;
}
