import { ArrayBufferTarget, Muxer } from '../vendor/webm-muxer.mjs';

export function videoSupport() {
  return {
    webcodecs: typeof VideoEncoder !== 'undefined' && typeof VideoFrame !== 'undefined',
    mediarecorder: typeof MediaRecorder !== 'undefined',
  };
}

export function describeVideoSupport() {
  const support = videoSupport();
  if (support.webcodecs) {
    return '将使用 WebCodecs 逐帧编码 WebM（VP9/VP8，支持离线逐帧导出与进度/取消）。';
  }
  if (support.mediarecorder) {
    return '浏览器不支持 WebCodecs，将回退 MediaRecorder（实时录制 WebM，渲染较慢时视频时长可能拉长）。';
  }
  return '当前浏览器不支持 WebCodecs 或 MediaRecorder，无法在本地导出视频。';
}

async function createWebCodecsWriter({ canvas, width, height, fps, bitrate, onMode }) {
  if (typeof VideoEncoder === 'undefined' || typeof VideoFrame === 'undefined') {
    return null;
  }
  const candidates = [
    { codec: 'vp09.00.10.08', webmCodec: 'V_VP9' },
    { codec: 'vp09.00.31.08', webmCodec: 'V_VP9' },
    { codec: 'vp8', webmCodec: 'V_VP8' },
  ];
  let selected = null;
  for (const candidate of candidates) {
    const config = {
      codec: candidate.codec,
      width,
      height,
      bitrate,
      framerate: fps,
    };
    try {
      const support = await VideoEncoder.isConfigSupported(config);
      if (support && support.supported) {
        selected = { ...candidate, config };
        break;
      }
    } catch {
      // Try the next codec.
    }
  }
  if (!selected) return null;

  const target = new ArrayBufferTarget();
  const muxer = new Muxer({
    target,
    video: {
      codec: selected.webmCodec,
      width,
      height,
      frameRate: fps,
    },
    firstTimestampBehavior: 'offset',
  });
  let encoderError = null;
  const encoder = new VideoEncoder({
    output: (chunk, meta) => {
      try {
        muxer.addVideoChunk(chunk, meta);
      } catch (error) {
        encoderError = error;
      }
    },
    error: (error) => {
      encoderError = error;
    },
  });
  encoder.configure(selected.config);
  if (onMode) {
    onMode(`WebCodecs / ${selected.webmCodec === 'V_VP9' ? 'VP9' : 'VP8'}`);
  }
  const frameDuration = Math.round(1_000_000 / fps);
  let aborted = false;

  return {
    mode: 'webcodecs',
    mime: 'video/webm',
    async addFrame(frameIndex) {
      if (aborted) throw new Error('cancelled');
      if (encoderError) throw encoderError;
      const frame = new VideoFrame(canvas, {
        timestamp: Math.round(frameIndex * 1_000_000 / fps),
        duration: frameDuration,
      });
      const keyFrame = frameIndex === 0 ||
        frameIndex % Math.max(1, Math.round(fps * 2)) === 0;
      encoder.encode(frame, { keyFrame });
      frame.close();
      while (encoder.encodeQueueSize > 4) {
        await new Promise((resolve) => setTimeout(resolve, 4));
        if (aborted) throw new Error('cancelled');
        if (encoderError) throw encoderError;
      }
    },
    async finish() {
      if (aborted) throw new Error('cancelled');
      await encoder.flush();
      if (encoderError) throw encoderError;
      encoder.close();
      muxer.finalize();
      return new Blob([target.buffer], { type: 'video/webm' });
    },
    abort() {
      aborted = true;
      try {
        encoder.close();
      } catch {
        // Ignore already closed encoder.
      }
    },
  };
}

async function createMediaRecorderWriter({ canvas, fps, bitrate, onMode }) {
  if (typeof MediaRecorder === 'undefined') return null;
  const mimeCandidates = [
    'video/webm;codecs=vp9',
    'video/webm;codecs=vp8',
    'video/webm',
  ];
  const mime = mimeCandidates.find((candidate) => MediaRecorder.isTypeSupported(candidate));
  if (!mime) return null;
  let stream;
  try {
    stream = canvas.captureStream(0);
  } catch {
    try {
      stream = canvas.captureStream(fps);
    } catch {
      return null;
    }
  }
  const track = stream.getVideoTracks()[0];
  const recorder = new MediaRecorder(stream, {
    mimeType: mime,
    videoBitsPerSecond: bitrate,
  });
  const chunks = [];
  let stoppedResolve;
  let stoppedReject;
  const stopped = new Promise((resolve, reject) => {
    stoppedResolve = resolve;
    stoppedReject = reject;
  });
  recorder.ondataavailable = (event) => {
    if (event.data && event.data.size > 0) chunks.push(event.data);
  };
  recorder.onstop = () => stoppedResolve();
  recorder.onerror = (event) => stoppedReject(event.error || new Error('MediaRecorder error'));
  const startTime = performance.now();
  recorder.start();
  if (onMode) onMode('MediaRecorder');
  let aborted = false;

  return {
    mode: 'mediarecorder',
    mime,
    async addFrame(frameIndex) {
      if (aborted) throw new Error('cancelled');
      if (track && typeof track.requestFrame === 'function') {
        track.requestFrame();
      }
      const targetTime = startTime + ((frameIndex + 1) * 1000) / fps;
      const wait = targetTime - performance.now();
      if (wait > 0) {
        await new Promise((resolve) => setTimeout(resolve, wait));
      }
    },
    async finish() {
      if (aborted) throw new Error('cancelled');
      if (recorder.state !== 'inactive') {
        recorder.stop();
      }
      await stopped;
      track.stop();
      return new Blob(chunks, { type: mime.split(';')[0] || 'video/webm' });
    },
    abort() {
      aborted = true;
      try {
        if (recorder.state !== 'inactive') recorder.stop();
      } catch {
        // Ignore stop errors.
      }
      try {
        track.stop();
      } catch {
        // Ignore track errors.
      }
    },
  };
}

export async function createVideoWriter(options) {
  const webCodecs = await createWebCodecsWriter(options);
  if (webCodecs) return webCodecs;
  return createMediaRecorderWriter(options);
}
