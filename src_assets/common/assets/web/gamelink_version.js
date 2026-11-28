/**
 * @brief Split the host's version string into the GameLink build commit and the upstream base version.
 *
 * Builds outside upstream's `master` report `<base>-<commit>`, plus `-dirty` for uncommitted changes, for example
 * `0.0.0-b59485bc` or `2026.914.1-b59485bc-dirty`. A base of `0.0.0` means no release tag was used and is dropped.
 *
 * @param {?string} version Version string from `/api/config`.
 * @return {{commit: ?string, base: ?string, dirty: boolean, raw: string}} Parsed version parts.
 */
export function parseGameLinkVersion(version) {
  const raw = String(version || '').trim();
  let rest = raw;
  const dirty = rest.endsWith('-dirty');
  if (dirty) {
    rest = rest.slice(0, -'-dirty'.length);
  }

  const match = /^(.*?)-([0-9a-f]{7,40})$/i.exec(rest);
  if (!match) {
    return { commit: null, base: rest || null, dirty, raw };
  }
  const base = match[1] && match[1] !== '0.0.0' ? match[1] : null;
  return { commit: match[2], base, dirty, raw };
}
