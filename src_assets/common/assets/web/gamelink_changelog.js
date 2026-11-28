import { marked } from 'marked'
// The repository's CHANGELOG.md, inlined by Vite at build time so the UI never fetches it.
import changelogSource from '../../../../CHANGELOG.md?raw'

/**
 * @brief Split the GameLink changelog into release groups and entries.
 *
 * `## ` headings start a group (`## [main]` becomes `main`) and `### ` headings start an entry; the title and intro
 * before the first group are skipped. The file is written newest first, so the order is kept.
 *
 * @param {string} markdown Changelog Markdown.
 * @return {{name: string, entries: {title: string, body: string}[]}[]} Groups in file order.
 */
export function parseChangelog(markdown) {
  const groups = [];
  let group = null;
  let entry = null;
  for (const line of String(markdown || '').split(/\r?\n/)) {
    const groupMatch = /^## +(.+?)\s*$/.exec(line);
    if (groupMatch) {
      group = { name: groupMatch[1].replace(/^\[(.*)]$/, '$1'), entries: [] };
      groups.push(group);
      entry = null;
      continue;
    }
    const entryMatch = /^### +(.+?)\s*$/.exec(line);
    if (entryMatch && group) {
      entry = { title: entryMatch[1], body: '' };
      group.entries.push(entry);
      continue;
    }
    if (entry) {
      entry.body += `${line}\n`;
    }
  }
  for (const g of groups) {
    for (const e of g.entries) {
      e.body = e.body.trim();
    }
  }
  return groups.filter(g => g.entries.length);
}

/**
 * @brief Render one changelog entry's Markdown body to HTML.
 *
 * The source is the repository's own changelog, bundled at build time, so it is trusted.
 *
 * @param {string} markdown Entry body.
 * @return {string} HTML.
 */
export function renderChangelogMarkdown(markdown) {
  return marked.parse(markdown || '', { gfm: true, breaks: false });
}

/** @brief The bundled changelog, parsed once. */
export const changelog = parseChangelog(changelogSource);
