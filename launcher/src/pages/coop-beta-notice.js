// The notice at the top of the Co-op page: co-op is still in beta, what that means for saves, and where to report a problem.
import { api } from '../api.js';
import { t } from '../i18n.js';
import { saveLogs } from '../log-bundle.js';
import { REPORT_URL } from '../settings-schema.js';
import { errText, esc, icon, toast } from '../ui.js';

export const coopBetaNotice = () => `
  <div class="banner warn">
    ${icon('triangle-alert')}
    <div class="grow">
      <strong>${esc(t('Co-op is still in beta.'))}</strong>
      <div>${esc(t('Things can go wrong, and a co-op world can lose progress. Your single-player saves are not changed: co-op worlds are kept apart, and a world made from a save uses a copy. If something goes wrong, save the logs and attach them to your report.'))}</div>
      <div class="ws-actions coop-beta-actions">
        <button class="btn sm on-art" id="ws-beta-logs">${icon('file-archive')}${esc(t('Save logs'))}</button>
        <button class="btn sm on-art" id="ws-beta-report">${icon('external-link')}${esc(t('Report a problem'))}</button>
      </div>
    </div>
  </div>`;

export function bindCoopBetaNotice(el) {
  el.querySelector('#ws-beta-logs')?.addEventListener('click', saveLogs);
  el.querySelector('#ws-beta-report')?.addEventListener('click', () => api.openLink({ url: REPORT_URL }).catch((e) => toast(errText(e), 'error')));
}
