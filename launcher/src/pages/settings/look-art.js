// Settings > Background: the SteamGridDB hero a game with a look of its own shows (look-art.js keeps the pick, themes.js paints it). The
// player's own API key lists the game's heroes (griddb_api.rs); each preview is fetched and kept by griddb.rs.
import { convertFileSrc } from '@tauri-apps/api/core';
import { api } from '../../api.js';
import { LOOKS, gameOf } from '../../games.js';
import { t } from '../../i18n.js';
import { chooseLookArt } from '../../themes.js';
import { askText, toast } from '../../ui.js';

const previewUrl = (path) => { try { return convertFileSrc(path, 'griddb-data'); } catch { return `griddb-data://localhost/${path}`; } };

export function createLookArtActions(h) {
  const { st } = h;
  const look = () => gameOf(st.game)?.look ?? null;
  st.lookArt = { hasKey: false, heroes: [], page: 0, more: false, loading: false };

  async function loadPage(page) {
    const id = LOOKS[look()]?.griddbGame;
    if (!id || !st.lookArt.hasKey || st.lookArt.loading) return;
    st.lookArt.loading = true;
    h.draw();
    try {
      const got = await api.griddbHeroes({ game: id, page });
      const heroes = await Promise.all(got.heroes.map(async (hero) => ({ ...hero, src: previewUrl(await api.griddbThumb({ url: hero.thumb }).catch(() => '')) })));
      Object.assign(st.lookArt, { heroes: page ? [...st.lookArt.heroes, ...heroes] : heroes, page, more: got.more });
    } catch (e) {
      toast(String(e), 'error');
    }
    st.lookArt.loading = false;
    h.draw();
  }

  async function load() {
    if (!look()) return;
    st.lookArt.hasKey = await api.griddbHasKey().catch(() => false);
    h.draw();
    await loadPage(0);
  }

  return {
    load,
    actions: {
      async 'griddb-key'() {
        const key = await askText({ title: t('SteamGridDB API key'), body: t('Your key stays on this PC and is sent only to SteamGridDB.'), label: t('SteamGridDB API key'), ok: t('Save'), max: 64 });
        if (!key) return;
        await api.griddbSetKey({ key });
        await load();
      },
      async 'griddb-key-remove'() {
        await api.griddbSetKey({ key: '' });
        Object.assign(st.lookArt, { hasKey: false, heroes: [], more: false });
        h.draw();
      },
      async 'look-art-pick'(i) {
        const hero = i === 'default' ? null : st.lookArt.heroes[Number(i)];
        await chooseLookArt(look(), hero ?? null);
        h.draw();
      },
      'look-art-more': () => loadPage(st.lookArt.page + 1),
    },
  };
}
