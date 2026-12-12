from dotenv import load_dotenv

load_dotenv()

from services.tts import generate_speech

text = """
Halo, nama saya Rumi.
Saya adalah robot AI pribadi kamu.
Sekarang saya sudah bisa berbicara.
Ada yang bisa saya bantu?
"""

result = generate_speech(text)

with open("test_speech.wav", "wb") as file:

    file.write(result["wav"])

with open("test_speech.pcm", "wb") as file:

    file.write(result["pcm"])

print()
print("==============================")
print("TTS SUCCESS")
print("==============================")
print("Sample rate:", result["sampleRate"])
print("Channels:", result["channels"])
print("Bits:", result["bitsPerSample"])
print("Duration:", result["audioDurationMs"])
print("Processing:", result["processingTimeMs"])