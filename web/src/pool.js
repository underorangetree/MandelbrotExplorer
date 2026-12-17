// Worker pool: each worker owns one single-threaded WASM instance and renders
// one tile at a time. Main thread schedules tiles and ignores stale generations.
export class RenderPool {
  constructor(workerCount = 2, options = {}) {
    this.workerCount = Math.max(1, workerCount);
    this.workerUrl = options.workerUrl || new URL('./worker.js', import.meta.url);
    this.workers = [];
    this.queue = [];
    this.jobs = new Map();
    this.nextId = 1;
    this.terminated = false;
    this.lastInitError = null;
    this.lastWorkerError = null;
  }

  async init() {
    if (this.workers.length > 0) return;
    const readyPromises = [];
    for (let index = 0; index < this.workerCount; index += 1) {
      const worker = new Worker(this.workerUrl, { type: 'module' });
      const slot = { worker, busy: false, job: null, index, readyResolve: null, readyReject: null };
      readyPromises.push(new Promise((resolve, reject) => {
        slot.readyResolve = resolve;
        slot.readyReject = reject;
      }));
      worker.onmessage = (event) => this.onMessage(slot, event.data);
      worker.onerror = (event) => this.onWorkerError(slot, event);
      this.workers.push(slot);
    }
    for (const slot of this.workers) {
      slot.worker.postMessage({ type: 'warmup' });
    }
    try {
      await Promise.all(readyPromises);
    } catch (error) {
      this.terminate();
      throw error;
    }
  }

  onMessage(slot, message) {
    if (!message) return;
    if (message.type === 'ready' || message.type === 'init-error') {
      const resolve = slot.readyResolve;
      const reject = slot.readyReject;
      slot.readyResolve = null;
      slot.readyReject = null;
      if (message.type === 'init-error') {
        this.lastInitError = message.error || 'worker initialization failed';
        if (reject) reject(new Error(this.lastInitError));
      } else if (resolve) {
        resolve();
      }
      return;
    }
    const job = slot.job;
    slot.busy = false;
    slot.job = null;
    if (job) {
      this.jobs.delete(message.id);
      if (message.type === 'result') {
        job.resolve(message);
      } else {
        job.reject(new Error(message.error || 'worker render failed'));
      }
    }
    this.pump(slot);
  }

  onWorkerError(slot, event) {
    const message = (event && event.message) || 'worker error';
    this.lastWorkerError = message;
    if (slot.readyReject) {
      this.lastInitError = message;
      slot.readyReject(new Error(message));
      slot.readyResolve = null;
      slot.readyReject = null;
    }
    const job = slot.job;
    slot.busy = false;
    slot.job = null;
    if (job) {
      this.jobs.delete(job.id);
      job.reject(new Error(message));
    }
    this.pump(slot);
  }

  pump(slot) {
    if (this.terminated || slot.busy) return;
    while (this.queue.length > 0) {
      const job = this.queue.shift();
      if (job.cancelled) {
        job.resolve(null);
        continue;
      }
      slot.busy = true;
      slot.job = job;
      job.slot = slot;
      this.jobs.set(job.id, job);
      slot.worker.postMessage({
        type: 'render',
        id: job.id,
        tile: job.tile,
        config: job.config,
        meta: job.meta,
      });
      return;
    }
  }

  renderTile(tile, config, meta = undefined, generation = 0) {
    if (this.terminated) {
      return Promise.resolve(null);
    }
    return new Promise((resolve, reject) => {
      const job = {
        id: this.nextId++,
        tile,
        config,
        meta,
        generation,
        resolve,
        reject,
        cancelled: false,
        slot: null,
      };
      this.queue.push(job);
      for (const slot of this.workers) {
        this.pump(slot);
      }
    });
  }

  dropStale(generation) {
    for (const job of this.queue) {
      if (job.generation < generation) {
        job.cancelled = true;
      }
    }
  }

  cancelQueued() {
    for (const job of this.queue) {
      job.cancelled = true;
    }
    for (const slot of this.workers) {
      this.pump(slot);
    }
  }

  terminate() {
    this.terminated = true;
    for (const job of this.jobs.values()) {
      job.reject(new Error('cancelled'));
    }
    this.jobs.clear();
    for (const job of this.queue) {
      job.resolve(null);
    }
    this.queue = [];
    for (const slot of this.workers) {
      if (slot.readyReject) {
        slot.readyReject(new Error('cancelled'));
        slot.readyResolve = null;
        slot.readyReject = null;
      }
      slot.worker.terminate();
    }
    this.workers = [];
  }
}

export function defaultWorkerCount() {
  const hardware = typeof navigator !== 'undefined' && navigator.hardwareConcurrency
    ? navigator.hardwareConcurrency
    : 2;
  return Math.max(1, Math.min(4, hardware - 1 || 1));
}
