
import os
import wave

import numpy as np
import torch

from silero_vad import (
    load_silero_vad,
    get_speech_timestamps,
)


# ==========================================
# CONFIGURATION
# ==========================================

SAMPLE_RATE = int(
    os.getenv("SAMPLE_RATE", "16000")
)

VAD_THRESHOLD = float(
    os.getenv("VAD_THRESHOLD", "0.65")
)

MIN_SPEECH_MS = int(
    os.getenv("VAD_MIN_SPEECH_MS", "300")
)

MIN_TOTAL_SPEECH_MS = int(
    os.getenv("VAD_MIN_TOTAL_SPEECH_MS", "400")
)

MIN_SILENCE_MS = int(
    os.getenv("VAD_MIN_SILENCE_MS", "250")
)

SPEECH_PAD_MS = int(
    os.getenv("VAD_SPEECH_PAD_MS", "150")
)


# ==========================================
# LOAD MODEL
# ==========================================

torch.set_num_threads(1)

print("[VAD] Loading Silero model...")

model = load_silero_vad(onnx=True)

print("[VAD] Model ready")


# ==========================================
# READ WAV
# ==========================================

def load_audio(file_path):

    with wave.open(file_path, "rb") as wav:

        sample_rate = wav.getframerate()

        channels = wav.getnchannels()

        sample_width = wav.getsampwidth()

        frames = wav.getnframes()

        if sample_rate != SAMPLE_RATE:
            raise ValueError(
                "Audio must be 16000 Hz"
            )

        if channels != 1:
            raise ValueError(
                "Audio must be mono"
            )

        if sample_width != 2:
            raise ValueError(
                "Audio must be PCM 16-bit"
            )

        if frames > SAMPLE_RATE * 30:
            raise ValueError(
                "Audio duration exceeds 30 seconds"
            )

        raw = wav.readframes(frames)

    samples = np.frombuffer(
        raw,
        dtype="<i2"
    )

    audio = samples.astype(
        np.float32
    ) / 32768.0

    return audio


# ==========================================
# DETECT HUMAN SPEECH
# ==========================================

def detect_speech(audio):

    if len(audio) == 0:

        return {
            "hasSpeech": False,
            "speechDurationMs": 0,
            "speechRatio": 0,
            "segments": [],
        }

    waveform = torch.from_numpy(
        audio
    )

    timestamps = get_speech_timestamps(
        waveform,

        model,

        sampling_rate=SAMPLE_RATE,

        threshold=VAD_THRESHOLD,

        min_speech_duration_ms=MIN_SPEECH_MS,

        min_silence_duration_ms=MIN_SILENCE_MS,

        speech_pad_ms=0,

        return_seconds=False,
    )

    speech_samples = sum(
        segment["end"] - segment["start"]
        for segment in timestamps
    )

    speech_duration_ms = (
        speech_samples /
        SAMPLE_RATE * 1000
    )

    speech_ratio = (
        speech_samples / len(audio)
    )

    has_speech = (
        speech_duration_ms >=
        MIN_TOTAL_SPEECH_MS
    )

    segments = [
        {
            "start": round(
                item["start"] / SAMPLE_RATE,
                3
            ),

            "end": round(
                item["end"] / SAMPLE_RATE,
                3
            ),
        }

        for item in timestamps
    ]

    return {
        "hasSpeech": has_speech,

        "speechDurationMs": round(
            speech_duration_ms
        ),

        "speechRatio": round(
            speech_ratio,
            4
        ),

        "segments": segments,
    }


# ==========================================
# TRIM LEADING AND TRAILING NOISE
# ==========================================

def trim_audio(audio, segments):

    if not segments:
        return np.array(
            [],
            dtype=np.float32
        )

    padding = int(
        SAMPLE_RATE *
        SPEECH_PAD_MS / 1000
    )

    start = max(
        0,
        int(
            segments[0]["start"] *
            SAMPLE_RATE
        ) - padding
    )

    end = min(
        len(audio),
        int(
            segments[-1]["end"] *
            SAMPLE_RATE
        ) + padding
    )

    # Preserve pauses between words.
    return audio[start:end]
