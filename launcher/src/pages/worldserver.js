// World Server (co-op v3) page: Host a server on this PC, Create server world, Console, and Join server list.
import './worldserver.css';
import { api } from '../api.js';
import { t } from '../i18n.js';
import { errText, esc, field, group, icon, row, segmented, toast, toggle } from '../ui.js';
import {
  DEFAULT_PORT, MAX_PLAYERS, formatConnectAddress, isServerReady, normalizeWorldName,
  PUBLIC_WORLD_RELAY, entryUsesRelay, newServerId, parseMaxPlayers, parsePort, relayOrPublic,
  validateHostSettings, validateServerEntry,
} from '../world-server-model.js';

const POLL_MS = 1500;
const READY_WAIT_MS = 180000;

export async function render(el, ctx) {
  let config = await api.getConfig();
  let worlds = await api.worldServerWorlds().catch(() => []);
  let hasStarter = await api.worldServerHasStarter().catch(() => false);
  let status = await api.worldServerStatus({ tailLines: 120 }).catch(() => ({
    running: false, ready: false, port: DEFAULT_PORT, worldDir: '', logPath: '', exitCode: null, logTail: [],
  }));

  let tab = 'host';
  let host = {
    world_dir: config.world_host?.world_dir || (worlds[0]?.path ?? ''),
    port: config.world_host?.port || DEFAULT_PORT,
    password: config.world_host?.password || '',
    max_players: config.world_host?.max_players || MAX_PLAYERS,
    mode: config.world_host?.mode || 'relay',
    relay: config.world_host?.relay || '',
    server_id: config.world_host?.server_id || newServerId(),
  };
  let servers = Array.isArray(config.world_servers) ? config.world_servers.map((s) => ({ ...s })) : [];
  let advOpen = host.mode === 'direct';
  let createOpen = false;
  let createName = '';
  let createSource = '';
  let addForm = { name: '', address: '', port: String(DEFAULT_PORT), password: '', relay: '', server_id: '' };
  let busy = false;
  let joiningWhenReady = false;
  let destroyed = false;

  async function persistConfig() {
    const safeHost = {
      ...host,
      port: parsePort(host.port, DEFAULT_PORT) ?? DEFAULT_PORT,
      max_players: parseMaxPlayers(host.max_players, MAX_PLAYERS) ?? MAX_PLAYERS,
    };
    config = { ...config, world_host: safeHost, world_servers: servers.map((s) => ({ ...s })) };
    await api.saveConfig({ config });
  }

  function hostErrorText(code) {
    if (code === 'no_world') return t('Choose or create a world folder first');
    if (code === 'bad_port') return t('Port must be between 1 and 65535');
    if (code === 'bad_max_players') return t('Max players must be between 1 and 4');
    if (code === 'bad_server_id') return t('Server ID must be 1 to 32 letters, numbers, hyphens or underscores.');
    return '';
  }

  function entryErrorText(code) {
    if (code === 'no_name') return t('Enter a server name');
    if (code === 'no_address') return t('Enter a server address');
    if (code === 'bad_port') return t('Port must be between 1 and 65535');
    if (code === 'bad_server_id') return t('Server ID must be 1 to 32 letters, numbers, hyphens or underscores.');
    return '';
  }

  async function refreshStatus() {
    if (destroyed) return;
    const next = await api.worldServerStatus({ tailLines: 120 }).catch(() => null);
    if (!next || destroyed) return;
    const wasRunning = status.running;
    const wasReady = status.ready;
    status = next;
    const logEl = el.querySelector('#ws-log');
    if (logEl) {
      const atBottom = logEl.scrollHeight - logEl.scrollTop - logEl.clientHeight < 24;
      logEl.textContent = status.logTail.length ? status.logTail.join('\n') : t('No log output yet.');
      if (atBottom) logEl.scrollTop = logEl.scrollHeight;
    }
    if (wasRunning !== status.running || wasReady !== status.ready) draw();
  }

  const pollTimer = setInterval(refreshStatus, POLL_MS);
  // the page's cleanup is render()'s return value (main.js runs it on leave); ctx has no onLeave
  const dispose = () => {
    destroyed = true;
    clearInterval(pollTimer);
  };

  function statusBadge() {
    if (status.running && status.ready) return `<span class="chip ok">${esc(t('Server ready'))}</span>`;
    if (status.running) return `<span class="chip">${esc(t('Server starting'))}</span>`;
    return `<span class="chip">${esc(t('Server stopped'))}</span>`;
  }

  function hostHtml() {
    const worldOpts = worlds.map((w) =>
      `<option value="${esc(w.path)}"${w.path === host.world_dir ? ' selected' : ''}>${esc(w.name)}</option>`,
    ).join('');
    const customSelected = host.world_dir && !worlds.some((w) => w.path === host.world_dir)
      ? `<option value="${esc(host.world_dir)}" selected>${esc(host.world_dir)}</option>`
      : '';

    const createPanel = createOpen ? `
      <div class="ws-create-box">
        <div class="ws-create-row">
          <strong>${esc(t('Create server world'))}</strong>
          <button class="btn quiet sm" data-act="close-create">${esc(t('Cancel'))}</button>
        </div>
        <div class="ws-create-row">
          ${field('ws-create-name', createName, t('World name'))}
        </div>
        <div class="ws-create-row">
          <button class="btn primary sm" data-act="create-from-current" ${busy ? 'disabled' : ''}>${esc(t('Copy current save'))}</button>
          <button class="btn sm" data-act="create-from-pick" ${busy ? 'disabled' : ''}>${esc(t('Copy another save folder'))}</button>
          ${hasStarter
            ? `<button class="btn sm" data-act="create-new" ${busy ? 'disabled' : ''}>${esc(t('New world'))}</button>`
            : `<button class="btn quiet sm" disabled title="${esc(t('No starter world template found'))}">${esc(t('New world'))} <span class="chip ws-badge-soon">${esc(t('Coming soon'))}</span></button>`}
        </div>
        <small class="muted">${esc(t('Your original single-player save is copied into a new world folder and never touched.'))}</small>
      </div>` : '';

    const relayRows = host.mode !== 'direct' ? `
          ${row(t('Relay address'), field('ws-relay', host.relay, PUBLIC_WORLD_RELAY, { mono: true }))}
          ${row(t('Server ID'), field('ws-server-id', host.server_id, 'my-island', { mono: true }))}
    ` : '';

    const connBanner = host.mode === 'direct'
      ? `<div class="banner warn">${icon('triangle-alert')}<div class="grow">${esc(t('Direct connect requires forwarding UDP port {port} on your router so friends can reach your PC.', { port: host.port }))}</div></div>`
      : `<div class="banner info">${icon('info')}<div class="grow">${esc(t('Relay mode lets friends join by Server ID without forwarding ports on your router.'))}</div></div>`;

    const consolePanel = (status.running || status.logTail.length) ? `
      <div class="ws-console">
        <div class="ws-head">
          <strong>${esc(t('Server console'))}</strong>
          <div class="ws-actions">
            <button class="btn sm" data-cmd="list" ${status.running ? '' : 'disabled'}>list</button>
            <button class="btn sm" data-cmd="save" ${status.running ? '' : 'disabled'}>save</button>
            <button class="btn sm" data-cmd="gather-logs" ${status.running ? '' : 'disabled'}>gather-logs</button>
            <button class="btn sm danger" data-act="stop" ${status.running && !busy ? '' : 'disabled'}>stop</button>
          </div>
        </div>
        <pre class="ws-log selectable" id="ws-log">${esc(status.logTail.length ? status.logTail.join('\n') : t('No log output yet.'))}</pre>
        <div class="ws-console-input">
          <input id="ws-cmd-input" type="text" placeholder="${esc(t('Type a console command (for example: help, list, save)'))}" ${status.running ? '' : 'disabled'} />
          <button class="btn sm" data-act="send-cmd" ${status.running ? '' : 'disabled'}>${esc(t('Send'))}</button>
        </div>
      </div>` : '';

    return `
      <div class="ws-section">
        <div class="ws-head">
          <div>${statusBadge()}</div>
          <div class="ws-actions">
            ${!status.running ? `
              <button class="btn primary" data-act="start" ${busy ? 'disabled' : ''}>${icon('play')}${esc(t('Start server'))}</button>
              <button class="btn" data-act="start-join" ${busy ? 'disabled' : ''}>${esc(t('Start and join'))}</button>
            ` : `
              <button class="btn" data-act="join-local" ${status.ready && !busy ? '' : 'disabled'}>${esc(t('Join local server'))}</button>
              <button class="btn danger" data-act="stop" ${busy ? 'disabled' : ''}>${esc(t('Stop server'))}</button>
            `}
          </div>
        </div>
        ${joiningWhenReady ? `<div class="banner info">${icon('info')}<div class="grow">${esc(t('Waiting for the world server to finish starting before joining...'))}</div></div>` : ''}
        ${group(t('World folder'), [`
          ${row(t('Selected world'), `
            <div class="ws-world-picker">
              <select id="ws-world-select" ${status.running ? 'disabled' : ''}>
                <option value="">${esc(t('Select a world folder'))}</option>
                ${worldOpts}
                ${customSelected}
              </select>
              <button class="btn sm" data-act="pick-world" ${status.running ? 'disabled' : ''}>${esc(t('Browse'))}</button>
              <button class="btn sm" data-act="open-create" ${status.running ? 'disabled' : ''}>${esc(t('Create server world'))}</button>
            </div>
          `)}
          ${createPanel}
        `])}
        ${group(t('Server settings'), [`
          ${row(t('Port'), field('ws-port', String(host.port), String(DEFAULT_PORT), { mono: true }))}
          ${row(t('Password'), field('ws-password', host.password, t('Optional')))}
          ${row(t('Max players'), field('ws-max-players', String(host.max_players), '4', { mono: true }))}
          ${row(t('Connection mode'), `<span class="chip">${esc(host.mode === 'direct' ? t('Direct connect') : t('Relay'))}</span>`)}
          ${relayRows}
        `])}
        ${connBanner}
        <details class="ws-adv" id="ws-adv"${advOpen ? ' open' : ''}>
          <summary>${icon('chevron-right')}${esc(t('Advanced'))}</summary>
          <div class="ws-adv-body">
            ${group(t('Direct connect'), [
              row(t('Use direct connect (UDP port forward)'), toggle('ws-direct-toggle', host.mode === 'direct')),
            ])}
          </div>
        </details>
        ${consolePanel}
      </div>`;
  }

  function joinHtml() {
    const items = servers.length
      ? servers.map((s) => `
        <div class="ws-server-item">
          <div class="ws-server-meta">
            <span class="ws-server-name">${esc(s.name)}</span>
            <span class="ws-server-addr">${esc(entryUsesRelay(s) ? `${relayOrPublic(s.relay)} / ${s.server_id}` : formatConnectAddress(s.address, s.port))}${s.password ? ` · ${esc(t('Password set'))}` : ''}</span>
          </div>
          <div class="ws-actions">
            <button class="btn primary sm" data-join="${esc(s.id)}" ${busy ? 'disabled' : ''}>${esc(t('Join'))}</button>
            <button class="btn quiet sm" data-remove="${esc(s.id)}" ${busy ? 'disabled' : ''}>${esc(t('Remove'))}</button>
          </div>
        </div>`).join('')
      : `<div class="muted">${esc(t('No saved servers yet. Add one below to join.'))}</div>`;

    return `
      <div class="ws-section">
        ${group(t('Saved servers'), [`<div class="ws-server-list">${items}</div>`])}
        ${group(t('Add a server'), [`
          <div class="ws-add-grid">
            ${field('ws-add-name', addForm.name, t('Server name'))}
            ${field('ws-add-addr', addForm.address, '127.0.0.1', { mono: true })}
            ${field('ws-add-port', addForm.port, String(DEFAULT_PORT), { mono: true })}
            ${field('ws-add-relay', addForm.relay, t('Relay address (optional)'), { mono: true })}
            ${field('ws-add-sid', addForm.server_id, t('Server ID (with relay)'), { mono: true })}
            ${field('ws-add-pass', addForm.password, t('Password (optional)'))}
          </div>
          <div class="ws-actions">
            <button class="btn primary sm" data-act="add-server">${esc(t('Add server'))}</button>
          </div>
        `])}
      </div>`;
  }

  function readHostInputs() {
    const sel = el.querySelector('#ws-world-select');
    if (sel) host.world_dir = sel.value;
    const portEl = el.querySelector('#ws-port');
    if (portEl) {
      const p = parsePort(portEl.value, null);
      host.port = p !== null ? p : portEl.value;
    }
    const passEl = el.querySelector('#ws-password');
    if (passEl) host.password = passEl.value;
    const maxEl = el.querySelector('#ws-max-players');
    if (maxEl) {
      const m = parseMaxPlayers(maxEl.value, null);
      host.max_players = m !== null ? m : maxEl.value;
    }
    const relayEl = el.querySelector('#ws-relay');
    if (relayEl) host.relay = relayEl.value.trim();
    const sidEl = el.querySelector('#ws-server-id');
    if (sidEl) host.server_id = sidEl.value.trim();
  }

  async function doStart(andJoin) {
    readHostInputs();
    const err = validateHostSettings(host);
    if (err) {
      toast(hostErrorText(err), err === 'relay_soon' ? 'info' : 'error');
      return;
    }
    busy = true;
    draw();
    try {
      await persistConfig();
      status = await api.worldServerStart({
        opts: {
          worldDir: host.world_dir,
          port: host.port,
          password: host.password,
          maxPlayers: host.max_players,
          mode: host.mode,
          relay: relayOrPublic(host.relay),
          serverId: host.server_id,
        },
      });
      toast(t('World server started'), 'ok');
      if (andJoin) {
        joiningWhenReady = true;
        busy = false;
        draw();
        const deadline = Date.now() + READY_WAIT_MS;
        while (!destroyed && Date.now() < deadline) {
          const st = await api.worldServerStatus({ tailLines: 120 }).catch(() => null);
          if (!st || !st.running) {
            joiningWhenReady = false;
            toast(t('World server stopped before becoming ready'), 'error');
            draw();
            return;
          }
          status = st;
          if (st.ready || isServerReady(st.logTail)) {
            joiningWhenReady = false;
            await api.worldServerJoin({ address: '127.0.0.1', port: host.port, password: host.password });
            toast(t('Joining local world server'), 'ok');
            draw();
            return;
          }
          await new Promise((r) => setTimeout(r, POLL_MS));
        }
        joiningWhenReady = false;
        if (!destroyed) toast(t('Timed out waiting for the world server to become ready'), 'error');
      }
    } catch (e) {
      toast(errText(e), 'error');
    } finally {
      busy = false;
      if (!destroyed) draw();
    }
  }

  async function doCreateNew() {
    const nameEl = el.querySelector('#ws-create-name');
    createName = normalizeWorldName(nameEl ? nameEl.value : createName);
    busy = true;
    draw();
    try {
      const created = await api.worldServerCreateNew({ name: createName || 'My World' });
      worlds = await api.worldServerWorlds().catch(() => worlds);
      host.world_dir = created.path;
      createOpen = false;
      createName = '';
      await persistConfig();
      toast(t('Created server world {name}', { name: created.name }), 'ok');
    } catch (e) {
      toast(errText(e), 'error');
    } finally {
      busy = false;
      if (!destroyed) draw();
    }
  }

  async function doCreate(pickFolder) {
    const nameEl = el.querySelector('#ws-create-name');
    createName = normalizeWorldName(nameEl ? nameEl.value : createName);
    let sourceDir = null;
    if (pickFolder) {
      const picked = await api.pickFolder({ title: t('Choose a single-player save folder'), start: createSource || null });
      if (!picked) return;
      createSource = picked;
      sourceDir = picked;
    }
    busy = true;
    draw();
    try {
      const created = await api.worldServerCreateFromSave({ name: createName || 'My World', sourceDir });
      worlds = await api.worldServerWorlds().catch(() => worlds);
      host.world_dir = created.path;
      createOpen = false;
      createName = '';
      await persistConfig();
      toast(t('Created server world {name}', { name: created.name }), 'ok');
    } catch (e) {
      toast(errText(e), 'error');
    } finally {
      busy = false;
      if (!destroyed) draw();
    }
  }

  function bind() {
    el.querySelectorAll('input[name="ws-tab"]').forEach((r) => {
      r.addEventListener('change', () => {
        if (!r.checked || r.value === tab) return;
        if (tab === 'host') readHostInputs();
        tab = r.value;
        draw();
      });
    });

    const adv = el.querySelector('#ws-adv');
    if (adv) adv.addEventListener('toggle', () => { advOpen = adv.open; });

    const directToggle = el.querySelector('#ws-direct-toggle');
    if (directToggle) {
      directToggle.addEventListener('change', async () => {
        readHostInputs();
        host.mode = directToggle.checked ? 'direct' : 'relay';
        await persistConfig().catch(() => {});
        draw();
      });
    }

    const worldSel = el.querySelector('#ws-world-select');
    if (worldSel) {
      worldSel.addEventListener('change', async () => {
        host.world_dir = worldSel.value;
        await persistConfig().catch(() => {});
      });
    }

    const sendCmd = async () => {
      const input = el.querySelector('#ws-cmd-input');
      if (!input || !input.value.trim()) return;
      const line = input.value.trim();
      input.value = '';
      try {
        await api.worldServerSend({ command: line });
        setTimeout(refreshStatus, 400);
      } catch (e) {
        toast(errText(e), 'error');
      }
    };

    const cmdInput = el.querySelector('#ws-cmd-input');
    if (cmdInput) {
      cmdInput.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') sendCmd();
      });
    }

    el.querySelectorAll('[data-cmd]').forEach((b) => {
      b.addEventListener('click', async () => {
        try {
          await api.worldServerSend({ command: b.dataset.cmd });
          setTimeout(refreshStatus, 400);
        } catch (e) {
          toast(errText(e), 'error');
        }
      });
    });

    el.querySelectorAll('[data-act]').forEach((b) => {
      b.addEventListener('click', async () => {
        const act = b.dataset.act;
        if (act === 'start') return doStart(false);
        if (act === 'start-join') return doStart(true);
        if (act === 'stop') {
          busy = true;
          draw();
          try {
            status = await api.worldServerStop();
            toast(t('World server stopped'), 'ok');
          } catch (e) {
            toast(errText(e), 'error');
          } finally {
            busy = false;
            if (!destroyed) draw();
          }
          return;
        }
        if (act === 'join-local') {
          try {
            await api.worldServerJoin({ address: '127.0.0.1', port: status.port || host.port, password: host.password });
            toast(t('Joining local world server'), 'ok');
          } catch (e) {
            toast(errText(e), 'error');
          }
          return;
        }
        if (act === 'pick-world') {
          const picked = await api.pickFolder({ title: t('Choose a world folder'), start: host.world_dir || null });
          if (picked) {
            host.world_dir = picked;
            await persistConfig().catch(() => {});
            draw();
          }
          return;
        }
        if (act === 'open-create') { createOpen = true; draw(); return; }
        if (act === 'close-create') { createOpen = false; draw(); return; }
        if (act === 'create-from-current') return doCreate(false);
        if (act === 'create-from-pick') return doCreate(true);
        if (act === 'create-new') return doCreateNew();
        if (act === 'send-cmd') return sendCmd();
        if (act === 'add-server') {
          addForm = {
            name: el.querySelector('#ws-add-name')?.value ?? '',
            address: el.querySelector('#ws-add-addr')?.value ?? '',
            port: el.querySelector('#ws-add-port')?.value ?? String(DEFAULT_PORT),
            password: el.querySelector('#ws-add-pass')?.value ?? '',
            relay: el.querySelector('#ws-add-relay')?.value ?? '',
            server_id: el.querySelector('#ws-add-sid')?.value ?? '',
          };
          const err = validateServerEntry(addForm);
          if (err) {
            toast(entryErrorText(err), 'error');
            return;
          }
          servers.push({
            id: `srv-${Date.now()}-${Math.floor(Math.random() * 10000)}`,
            name: addForm.name.trim(),
            address: addForm.address.trim(),
            port: parsePort(addForm.port, DEFAULT_PORT) ?? DEFAULT_PORT,
            password: addForm.password,
            relay: addForm.relay.trim(),
            server_id: addForm.server_id.trim(),
          });
          addForm = { name: '', address: '', port: String(DEFAULT_PORT), password: '', relay: '', server_id: '' };
          await persistConfig().catch((e) => toast(errText(e), 'error'));
          draw();
        }
      });
    });

    el.querySelectorAll('[data-join]').forEach((b) => {
      b.addEventListener('click', async () => {
        const entry = servers.find((s) => s.id === b.dataset.join);
        if (!entry) return;
        try {
          await api.worldServerJoin({
            address: entry.address || '',
            port: entry.port || DEFAULT_PORT,
            password: entry.password || '',
            relay: entryUsesRelay(entry) ? relayOrPublic(entry.relay) : null,
            serverId: entry.server_id || null,
          });
          toast(t('Joining {name}', { name: entry.name }), 'ok');
        } catch (e) {
          toast(errText(e), 'error');
        }
      });
    });

    el.querySelectorAll('[data-remove]').forEach((b) => {
      b.addEventListener('click', async () => {
        servers = servers.filter((s) => s.id !== b.dataset.remove);
        await persistConfig().catch((e) => toast(errText(e), 'error'));
        draw();
      });
    });
  }

  function draw() {
    el.innerHTML = `
      <div class="page worldserver">
        <div class="ws-head">
          <h1>${esc(t('Servers'))}</h1>
          ${segmented('ws-tab', [
            { value: 'host', label: t('Host a server') },
            { value: 'join', label: t('Join a server') },
          ], tab, { label: t('Servers') })}
        </div>
        ${tab === 'host' ? hostHtml() : joinHtml()}
      </div>`;
    bind();
    const logEl = el.querySelector('#ws-log');
    if (logEl) logEl.scrollTop = logEl.scrollHeight;
  }

  draw();
  return dispose;
}
