// Co-op's own setup on the Co-op page: whether the co-op programs are there, the button that asks for them, and the progress. Set up makes
// them last and only for a player who asked (setup_run.rs), so the rest of the launcher knows nothing of them and a failure shows only here.
import { setupStepOf } from '../action.js';
import { api } from '../api.js';
import { fromBackend } from '../backend-text.js';
import { t } from '../i18n.js';
import { store } from '../store.js';
import { esc, icon, toast } from '../ui.js';

const running = () => store.state.setup?.progress?.state === 'running';
const NO_FILES = new Set(['no_files', 'bad_files', 'no_exe', 'no_runtime', 'mixed_release']);   // Set up cannot start: its page says why

/** `el`: the page, with <div id="ws-coop-setup"> in it. `busy()`: the server runs. `onChange()`: the programs may have changed. */
export function coopSetup(el, ctx, { busy, onChange }) {
  let coop = null;   // coop_setup: { state: 'ready' | 'old' | 'missing' | 'none', error }, null until it is known
  let wasRunning = running();

  async function load() {
    coop = await api.coopSetup().catch(() => null);
    draw();
  }

  const text = () => {
    if (coop.state === 'none') return [t('Co-op is not in this download'), t('This version of Recompia comes without the co-op programs, so you cannot host or join a world with it.')];
    if (coop.state === 'old') return [t('Co-op needs an update'), t('Update co-op before you host or join a world. It can take a while. Single-player stays as it is.')];
    return [t('Co-op is not set up yet'), t('Recompia builds the co-op programs from your game files. This can take up to an hour and needs about 500 MB. Single-player stays as it is.')];
  };

  /** Fills the page's place for it; the page calls it after each draw of its own. */
  function draw() {
    const box = el.querySelector('#ws-coop-setup');
    if (!box) return;
    if (!coop || coop.state === 'ready') { box.innerHTML = ''; return; }
    const [title, line] = text();
    const act = running()
      ? `<progress max="100" aria-label="${esc(t('Setup progress'))}"></progress><div id="ws-coop-msg"></div>
         <button class="btn sm on-art" id="ws-coop-pause">${icon('pause')}${esc(t('Pause'))}</button>`
      : `${coop.error ? `<div class="selectable">${esc(t('The last try failed: {error}', { error: fromBackend(coop.error) }))}</div>` : ''}
         ${coop.state === 'none' ? '' : `<button class="btn primary sm" id="ws-coop-go">${icon('wrench')}${esc(coop.state === 'old' ? t('Update co-op') : t('Set up co-op'))}</button>`}`;
    box.innerHTML = `
      <div class="banner ${coop.error && !running() ? 'danger' : 'info'}">
        ${icon(coop.error && !running() ? 'circle-x' : 'info')}
        <div class="grow ws-coop-setup"><strong>${esc(title)}</strong><div>${esc(line)}</div>${act}</div>
      </div>`;
    box.querySelector('#ws-coop-pause')?.addEventListener('click', () => store.pauseSetup());
    box.querySelector('#ws-coop-go')?.addEventListener('click', start);
    tick();
  }

  function tick() {
    const bar = el.querySelector('#ws-coop-setup progress');
    if (!bar) return;
    const p = store.state.setup.progress;
    const { pct } = setupStepOf(p);
    if (pct === null) bar.removeAttribute('value');
    else bar.value = pct;
    el.querySelector('#ws-coop-msg').textContent = fromBackend(p.message);
  }

  function start() {
    if (busy()) return toast(t('Stop the world server first.'), 'error');
    if (NO_FILES.has(store.state.app?.readiness?.kind)) return ctx.go('setup');
    return store.startSetup({ coop: true });
  }

  ctx.on((_s, why) => {
    if (why !== 'setup') return;
    if (running() === wasRunning) return tick();
    wasRunning = running();
    draw();
    if (!wasRunning) load().then(onChange);
  });
  load();

  return {
    draw,
    /** True when the programs cannot be started yet; it shows the player the button for that. */
    blocked() {
      if (!coop || coop.state === 'ready') return false;
      toast(text()[0], 'error');
      el.querySelector('#ws-coop-setup')?.scrollIntoView({ block: 'center' });
      el.querySelector('#ws-coop-setup button')?.focus();
      return true;
    },
  };
}
