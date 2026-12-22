export function createStatusPoller(options: {
  ready: () => boolean;
  refresh: () => Promise<void>;
  onError: (error: unknown) => Promise<void>;
  intervalMs?: number;
}) {
  let active = false;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let inFlight: Promise<void> | undefined;
  function stop() { active = false; clearTimeout(timer); }
  function schedule() {
    clearTimeout(timer);
    if (active) timer = setTimeout(tick, options.intervalMs ?? 2000);
  }
  function tick() {
    if (!active) return;
    if (inFlight || !options.ready()) { schedule(); return; }
    inFlight = Promise.resolve().then(options.refresh).catch(async error => {
      stop();
      await options.onError(error);
    }).finally(() => { inFlight = undefined; schedule(); });
  }
  return {
    start() { if (!active) { active = true; schedule(); } },
    trigger() { if (active) tick(); },
    stop,
    waitUntilIdle() { return inFlight ?? Promise.resolve(); },
  };
}
