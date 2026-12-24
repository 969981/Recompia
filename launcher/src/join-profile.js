// The profile that joins co-op worlds: picked in "Join as" on co-op's Home (pages/worldserver.js), whose own mods co-op's Mods page
// (pages/mods.js) shows and changes. Kept while the launcher runs, not on disk: every start of the launcher begins with the default
// profile, so existing players keep their co-op identity, bag, and name unless they pick another.
let picked = null;

/** The id of the profile that joins, out of these (profiles_list `profiles`). */
export function joinProfile(profiles) {
  const has = (id) => profiles.some((p) => p.id === id);
  if (picked && has(picked)) return picked;
  return has('default') ? 'default' : (profiles[0]?.id || 'default');
}

export const pickJoinProfile = (id) => { picked = id; };
