export const BEGIN_MARK = '# BEGIN dsh-rpa (managed by ReverseProxyAll)'
export const END_MARK = '# END dsh-rpa'

function countLeadingSpaces(line) {
  let n = 0
  while (n < line.length && line[n] === ' ') n++
  return n
}

function isRpaItemLines(itemLines) {
  return itemLines.some((l) => {
    const t = l.trim()
    return (
      /^(?:-\s+)?id:\s*['"]?dsh-rpa['"]?\s*$/.test(t) ||
      /^(?:-\s+)?name:\s*['"]?\.\/local-plugins\/dsh-rpa\/dist\/index\.js['"]?\s*$/.test(t)
    )
  })
}

/**
 * Line/indent-aware YAML helper that removes ONLY the `dsh-rpa` plugin entry from `cordis.patch.yml`,
 * preserving sibling plugins inside merged `- insert:` blocks, preserving DSH/user entries (such as
 * `agent-default-model`) even if serialized inside BEGIN/END markers, and removing standalone `[]`
 * when real entries exist.
 */
export function stripDshRpaEntriesFromPatch(existing) {
  const rawLines = String(existing || '').replace(/\r\n/g, '\n').split('\n')

  // First remove our managed marker comment lines (keeping ALL non-marker lines inside!).
  const lines = rawLines.filter((l) => {
    const t = l.trim()
    return t !== BEGIN_MARK && t !== END_MARK
  })

  const out = []
  let i = 0
  while (i < lines.length) {
    const line = lines[i]
    const trimmed = line.trim()

    // Check for a top-level `- insert:` patch block
    if (/^-\s+insert:\s*$/.test(trimmed)) {
      const insertIndent = countLeadingSpaces(line)
      const blockStart = i
      i += 1
      // Collect all lines belonging to this `- insert:` block (indented deeper than `insertIndent`, or blank)
      const blockBody = []
      while (i < lines.length) {
        const l = lines[i]
        const t = l.trim()
        if (t !== '' && !t.startsWith('#') && countLeadingSpaces(l) <= insertIndent) {
          break
        }
        blockBody.push(l)
        i += 1
      }

      // Split blockBody into child list items (`- ...` at the child item indent level)
      let childIndent = -1
      for (const bl of blockBody) {
        const bt = bl.trim()
        if (bt.startsWith('- ')) {
          childIndent = countLeadingSpaces(bl)
          break
        }
      }

      if (childIndent < 0) {
        // No list items under `- insert:`, preserve verbatim
        out.push(lines[blockStart], ...blockBody)
        continue
      }

      const items = []
      let curItem = null
      const leadingComments = []
      for (const bl of blockBody) {
        const bt = bl.trim()
        const ind = countLeadingSpaces(bl)
        if (bt.startsWith('- ') && ind === childIndent) {
          if (curItem) items.push(curItem)
          curItem = [bl]
        } else if (curItem) {
          curItem.push(bl)
        } else {
          leadingComments.push(bl)
        }
      }
      if (curItem) items.push(curItem)

      const keptItems = items.filter((item) => !isRpaItemLines(item))
      if (keptItems.length > 0) {
        out.push(lines[blockStart], ...leadingComments)
        for (const item of keptItems) {
          out.push(...item)
        }
      }
      // If keptItems is empty, drop the empty `- insert:` header completely.
      continue
    }

    // Also handle any standalone top-level `- id: dsh-rpa` item outside `- insert:`
    if (/^-\s+(?:id|name):/.test(trimmed)) {
      const itemIndent = countLeadingSpaces(line)
      const itemLines = [line]
      let j = i + 1
      while (j < lines.length) {
        const l = lines[j]
        const t = l.trim()
        if (t === '' || t.startsWith('#')) {
          itemLines.push(l)
          j += 1
          continue
        }
        if (countLeadingSpaces(l) <= itemIndent) break
        itemLines.push(l)
        j += 1
      }
      if (isRpaItemLines(itemLines)) {
        i = j
        continue
      }
    }

    out.push(line)
    i += 1
  }

  // Collapse excess blank lines and strip standalone `[]` if real non-comment YAML content exists.
  const hasRealContent = out.some((l) => {
    const t = l.trim()
    return t !== '' && !t.startsWith('#') && t !== '[]'
  })
  const filtered = hasRealContent ? out.filter((l) => l.trim() !== '[]') : out
  return filtered.join('\n').replace(/\n{3,}/g, '\n\n').trimEnd()
}

export function buildInstalledPatch(existing, relativeEntry = './local-plugins/dsh-rpa/dist/index.js') {
  const managedBlock = [
    BEGIN_MARK,
    '- insert:',
    '    - id: dsh-rpa',
    `      name: '${relativeEntry}'`,
    END_MARK,
  ].join('\n')

  let cleaned = stripDshRpaEntriesFromPatch(existing)
  // Auto-upgrade legacy RPA preset model IDs in user's agent-default-model block if present
  cleaned = cleaned
    .replace(/(\bmodel:\s*['"]?)web-ai-text(['"]?)/g, '$1rpa-text$2')
    .replace(/(\bmodel:\s*['"]?)web-ai-limited-files(['"]?)/g, '$1rpa-files$2')
    .replace(/(\bmodel:\s*['"]?)web-ai-zip-bundle(['"]?)/g, '$1rpa-zip$2')

  const stripped = cleaned.replace(/^\s*#.*$/gm, '').trim()
  if (stripped === '' || stripped === '[]') {
    const comments = cleaned
      .split(/\r?\n/)
      .filter((line) => line.trim().startsWith('#'))
      .join('\n')
    return (comments ? `${comments}\n` : '') + `${managedBlock}\n`
  }
  return `${cleaned.replace(/\s*$/, '')}\n\n${managedBlock}\n`
}

export function buildUninstalledPatch(existing) {
  const cleaned = stripDshRpaEntriesFromPatch(existing)
  const nonComment = cleaned.replace(/^\s*#.*$/gm, '').trim()
  if (nonComment === '' || nonComment === '[]') {
    const comments = cleaned
      .split(/\r?\n/)
      .filter((line) => line.trim().startsWith('#'))
      .join('\n')
    return (comments ? `${comments}\n` : '') + '[]\n'
  }
  return `${cleaned.trimEnd()}\n`
}
