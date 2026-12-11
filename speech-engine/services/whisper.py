
import os
import time

import numpy as np

import mlx_whisper


# ==========================================
# CONFIGURATION
# ==========================================

MODEL_NAME = os.getenv(
    "WHISPER_MODEL",
    "mlx-community/whisper-small-mlx"
)

LANGUAGE = os.getenv(
    "WHISPER_LANGUAGE",
    "id"
)


# ==========================================
# TRANSCRIBE AUDIO
# ==========================================

def transcribe_audio(audio):

    started = time.perf_counter()

    result = mlx_whisper.transcribe(

        np.asarray(
            audio,
            dtype=np.float32
        ),

        path_or_hf_repo=MODEL_NAME,

        language=LANGUAGE,

        task="transcribe",

        temperature=0.0,

        condition_on_previous_text=False,

        no_speech_threshold=0.6,

        logprob_threshold=-1.0,

        verbose=None,
    )

    duration_ms = round(
        (
            time.perf_counter() -
            started
        ) * 1000
    )

    text = result.get(
        "text",
        ""
    ).strip()

    segments = []

    for segment in result.get(
        "segments",
        []
    ):

        segments.append({
            "start": float(
                segment["start"]
            ),

            "end": float(
                segment["end"]
            ),

            "text": segment.get(
                "text",
                ""
            ).strip(),
        })

    return {
        "text": text,

        "language": result.get(
            "language",
            LANGUAGE
        ),

        "model": MODEL_NAME,

        "processingTimeMs": duration_ms,

        "segments": segments,
    }
