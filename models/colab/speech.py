#!/usr/bin/env python3
# Dictation on the Colab machine: Whisper on its GPU through transformers,
# which Colab's machines come with (whisper.cpp has no Linux CUDA build to
# fetch, and building one there takes longer than the session lasts).
#   speech.py <model> <port>
# POST a WAV (16-bit PCM, any rate, mono or not) to /transcribe and the text
# comes back; GET /health says "ok" once the model is loaded, and /uses how
# many it has transcribed. It listens on the loopback only, reached through
# sxn-models' tunnel.

import io
import os
import sys
import threading
import traceback
import wave
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import numpy as np
import torch
from transformers import pipeline

model, port = sys.argv[1], int(sys.argv[2])
asr = None
busy = threading.Lock()
uses = 0


def load():
    global asr
    try:
        asr = pipeline("automatic-speech-recognition", model=model,
                       dtype=torch.float16, device="cuda:0", chunk_length_s=30)
    except Exception:
        # Ended rather than "loading" for ever: the setup shows the log.
        traceback.print_exc()
        os._exit(1)
    print(f"{model} loaded", flush=True)


def samples(data):
    with wave.open(io.BytesIO(data)) as w:
        if w.getsampwidth() != 2:
            raise ValueError("16-bit PCM only")
        rate, channels = w.getframerate(), w.getnchannels()
        frames = w.readframes(w.getnframes())
    audio = np.frombuffer(frames, dtype="<i2").astype(np.float32) / 32768
    if channels > 1:
        audio = audio[:len(audio) // channels * channels].reshape(-1, channels).mean(axis=1)
    return {"raw": audio, "sampling_rate": rate}


class Handler(BaseHTTPRequestHandler):
    def reply(self, code, text):
        body = text.encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        # /uses: how many it has transcribed, which sxn-models' idle watcher
        # compares from one minute to the next
        if self.path == "/uses":
            return self.reply(200, str(uses))
        if self.path != "/health":
            return self.reply(404, "")
        self.reply(200 if asr else 503, "ok" if asr else "loading")

    def do_POST(self):
        if self.path != "/transcribe":
            return self.reply(404, "")
        if not asr:
            return self.reply(503, "loading")
        data = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        try:
            audio = samples(data)
        except (wave.Error, EOFError, ValueError) as e:
            return self.reply(400, str(e))
        global uses
        with busy:
            uses += 1
            out = asr(audio, generate_kwargs={"language": "en", "task": "transcribe"})
        self.reply(200, out["text"].strip())


threading.Thread(target=load, daemon=True).start()
ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
