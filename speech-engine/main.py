
import os
import time
import tempfile
import threading

from dotenv import load_dotenv

load_dotenv()

from typing import Literal

from pydantic import BaseModel, Field

from fastapi.responses import Response

from services.tts import (
    generate_speech,
    get_tts_status,
)

from fastapi import (
    FastAPI,
    File,
    UploadFile,
    HTTPException,
)

from services.vad import (
    load_audio,
    detect_speech,
    trim_audio,
)

from services.whisper import (
    transcribe_audio,
)
class TTSRequest(BaseModel):

    text: str = Field(
        min_length=1,
        max_length=500
    )

    format: Literal["wav", "pcm"] = "wav"

# ==========================================
# CONFIGURATION
# ==========================================

MAX_AUDIO_BYTES = 2 * 1024 * 1024

inference_lock = threading.Lock()


# ==========================================
# APPLICATION
# ==========================================

app = FastAPI(
    title="Mini AI Agent Speech Engine",
    version="1.0.0",
)


# ==========================================
# HEALTH CHECK
# ==========================================

@app.get("/health")
def health():

    return {
        "success": True,

        "service": "speech-engine",

        "vad": "silero",

        "speechToText": "mlx-whisper",

        "status": "ready",
    }


# ==========================================
# SPEECH PROCESSING
# ==========================================

@app.post("/api/speech/process")
def process_speech(
    file: UploadFile = File(...)
):

    started = time.perf_counter()

    temp_path = None

    try:

        content = file.file.read(
            MAX_AUDIO_BYTES + 1
        )

        if not content:
            raise HTTPException(
                status_code=400,
                detail="Empty audio file"
            )

        if len(content) > MAX_AUDIO_BYTES:
            raise HTTPException(
                status_code=413,
                detail="Audio file too large"
            )

        with tempfile.NamedTemporaryFile(
            suffix=".wav",
            delete=False
        ) as temp:

            temp.write(content)

            temp_path = temp.name

        # Serialize AI inference.
        with inference_lock:

            audio = load_audio(
                temp_path
            )

            vad_result = detect_speech(
                audio
            )

            print(
                "[VAD]",
                vad_result
            )

            # ==================================
            # REJECT NON-SPEECH AUDIO
            # ==================================

            if not vad_result["hasSpeech"]:

                return {
                    "success": True,

                    "accepted": False,

                    "reason": "no_human_speech",

                    "text": "",

                    "vad": vad_result,

                    "processingTimeMs": round(
                        (
                            time.perf_counter() -
                            started
                        ) * 1000
                    ),
                }

            # ==================================
            # REMOVE EXCESS SILENCE
            # ==================================

            speech_audio = trim_audio(
                audio,
                vad_result["segments"]
            )

            # ==================================
            # WHISPER TRANSCRIPTION
            # ==================================

            transcription = transcribe_audio(
                speech_audio
            )

        text = transcription["text"]

        if not text:

            return {
                "success": True,

                "accepted": False,

                "reason": "empty_transcription",

                "text": "",

                "vad": vad_result,
            }

        print("[WHISPER] Text:", text)

        return {
            "success": True,

            "accepted": True,

            "text": text,

            "vad": vad_result,

            "transcription": transcription,

            "processingTimeMs": round(
                (
                    time.perf_counter() -
                    started
                ) * 1000
            ),
        }

    except HTTPException:
        raise

    except ValueError as error:

        raise HTTPException(
            status_code=400,

            detail=str(error)
        )

    except Exception as error:

        print("[ERROR]", str(error))

        raise HTTPException(
            status_code=500,

            detail="Speech processing failed"
        )

    finally:

        if (
            temp_path and
            os.path.exists(temp_path)
        ):

            os.remove(temp_path)

        file.file.close()


@app.get("/api/tts/health")
def tts_health():

    return {
        "success": True,
        **get_tts_status(),
    }

@app.post("/api/tts/generate")
def generate_tts(request: TTSRequest):

    try:

        result = generate_speech(
            request.text
        )

        headers = {
            "X-Sample-Rate":
                str(result["sampleRate"]),

            "X-Channels":
                str(result["channels"]),

            "X-Bits-Per-Sample":
                str(result["bitsPerSample"]),

            "X-Audio-Duration-Ms":
                str(result["audioDurationMs"]),

            "X-Processing-Time-Ms":
                str(result["processingTimeMs"]),
        }

        # ==================================
        # RAW PCM FOR ESP8266
        # ==================================

        if request.format == "pcm":

            return Response(
                content=result["pcm"],

                media_type="application/octet-stream",

                headers=headers,
            )

        # ==================================
        # WAV FOR TESTING
        # ==================================

        return Response(
            content=result["wav"],

            media_type="audio/wav",

            headers=headers,
        )

    except ValueError as error:

        raise HTTPException(
            status_code=400,

            detail=str(error),
        )

    except Exception as error:

        print(
            "[TTS ERROR]",
            str(error)
        )

        raise HTTPException(
            status_code=500,

            detail="Text to speech failed",
        )