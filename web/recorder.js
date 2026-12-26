// Sends the microphone's samples to the page as they come, uncompressed.
class Recorder extends AudioWorkletProcessor {
  constructor() {
    super();
    this.block = new Float32Array(1024);
    this.n = 0;
  }
  process([input]) {
    const x = input[0];
    if (x) {
      for (let i = 0; i < x.length; ++i) {
        this.block[this.n++] = x[i];
        if (this.n === this.block.length) {
          this.port.postMessage(this.block);
          this.n = 0;
        }
      }
    }
    return true;
  }
}
registerProcessor('recorder', Recorder);
