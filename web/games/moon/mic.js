// Runs beside the page, on the browser's audio thread: turns what the microphone hears into
// pieces of 60 ms at 8000 samples a second.
class Mic extends AudioWorkletProcessor {
  piece = new Float32Array(480);
  filled = 0;
  sum = 0;
  count = 0;
  passed = 0;

  process([input]) {
    const samples = input[0];
    if (!samples) return true;
    const step = sampleRate / 8000;
    for (const sample of samples) {
      this.sum += sample;
      this.count++;
      if (++this.passed < step) continue;
      this.passed -= step;
      this.piece[this.filled++] = this.sum / this.count;
      this.sum = this.count = 0;
      if (this.filled < this.piece.length) continue;
      this.port.postMessage(this.piece);
      this.filled = 0;
    }
    return true;
  }
}
registerProcessor("mic", Mic);
