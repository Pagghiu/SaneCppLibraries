/*
  amalgamationCore.js — Core amalgamation logic (runtime-agnostic)

  Purpose
  - Single source of truth for building single-file headers matching Python output.
  - Used by both the browser app (see app.js) and the local CLI (see cli.js).

  Context interface
  - ctx.ref: selected ref (branch/tag/sha); informational for filesystem
  - ctx.listTree(ref): Promise<Array<{ type: 'blob', path: string }>> — repository tree listing (subset ok)
  - ctx.readFile(ref, path): Promise<string> — reads file text for a repo-relative path
  - ctx.getVersionString(ref): Promise<string> — version line (e.g. "release_xxx (abc1234)")
  - ctx.dependencies: object parsed from Support/SingleFileLibs/Dependencies.json
  - ctx.orderDir: optional, defaults to 'Support/SingleFileLibs' (where SaneCpp<Lib>.json lives)
  - ctx.lineEndings: optional, 'lf' or 'crlf', defaults to 'lf' (or system default for CLI)

  Behavior
  - Honors per-library order file includeOrder/implementationOrder when present
  - Otherwise derives default order: public headers (.h not in Internal/) then .cpp files
  - Shares a processed set across header+implementation to avoid duplicate inlining
  - Inlines only includes from the same library; strips cross-library includes
  - Strips #pragma once and aggregates Copyright/SPDX
  - Exact newline policy per inlined section: rstrip + "\n\n" (matches Python)

  Exported API
  - buildSingleLibraryHeaderUsingContext(libraryName, ctx): Promise<string>
  - buildSingleLibraryHeadersUsingContext(libraryName, ctx): Promise<{ regular, standalone }>
*/

function getLineEnding(ctx) {
  if (ctx.lineEndings === 'crlf') return '\r\n';
  if (ctx.lineEndings === 'lf') return '\n';
  // For CLI: use OS default
  if (typeof process !== 'undefined') {
    return process.platform === 'win32' ? '\r\n' : '\n';
  }
  return '\n'; // Default to LF for browser
}

export function divider() {
  return '//' + '-'.repeat(118) + '\n';
}

export function countLoc(content) {
  let code = 0, comments = 0, inBlock = false;
  const lines = content.split(/\r?\n/);
  for (const line of lines) {
    const s = line.trim();
    if (!s) { comments++; continue; }
    if (inBlock) { comments++; if (s.includes('*/')) inBlock = false; continue; }
    if (s.startsWith('//')) { comments++; continue; }
    if (s.startsWith('/*')) { comments++; if (!s.includes('*/')) inBlock = true; continue; }
    code++;
  }
  comments--; // end of file newline
  return { code, comments };
}

function normalizeContentForHash(content) {
  return content.replace(/\r\n/g, '\n').replace(/\r/g, '\n');
}

async function calculateContentHash(headers, sources) {
  const content = normalizeContentForHash(headers + sources);
  const bytes = new TextEncoder().encode(content);
  let digest;
  if (globalThis.crypto && globalThis.crypto.subtle) {
    digest = await globalThis.crypto.subtle.digest('SHA-256', bytes);
  } else {
    const { createHash } = await import('node:crypto');
    return createHash('sha256').update(content, 'utf8').digest('hex').slice(0, 16).toUpperCase();
  }
  return Array.from(new Uint8Array(digest))
    .map(b => b.toString(16).padStart(2, '0'))
    .join('')
    .slice(0, 16)
    .toUpperCase();
}

function macroLibraryName(libraryName) {
  return libraryName.replace(/[^A-Za-z0-9]/g, '_').toUpperCase();
}

function joinPath(dir, rel) {
  if (rel.startsWith('/')) return rel.slice(1);
  const parts = (dir + '/' + rel).split('/');
  const stack = [];
  for (const part of parts) {
    if (part === '' || part === '.') continue;
    if (part === '..') { stack.pop(); continue; }
    stack.push(part);
  }
  return stack.join('/');
}

function libraryNameFromPath(path) {
  const parts = path.split('/');
  if ((parts[0] === 'Libraries' || parts[0] === 'LibrariesExtra') && parts.length > 1) return parts[1];
  return null;
}

function isPublicHeader(path, libraryName) {
  if (!path.endsWith('.h')) return false;
  if (!path.startsWith(`Libraries/${libraryName}/`)) return false;
  return !path.includes('/Internal/');
}

async function processFileRecursively({ path, processedSet, ctx, targetLibrary, treePathsSet, authorsInfo, spdxSet }) {
  const normalizedPath = path;
  if (processedSet.has(normalizedPath)) return '';
  processedSet.add(normalizedPath);

  let content = '';
  const pathParts = normalizedPath.split('/');
  if ((pathParts[0] === 'Libraries' || pathParts[0] === 'LibrariesExtra') && pathParts.length > 2) {
    const relativeToLibs = pathParts.slice(1).join('/');
    const eol = getLineEnding(ctx);
    content += divider().replace(/\n$/, eol);
    content += `// ${relativeToLibs}${eol}`;
    content += divider().replace(/\n$/, eol);
  }

  let fileText;
  try {
    fileText = await ctx.readFile(ctx.ref, normalizedPath);
  } catch (e) {
    return '';
  }
  const eol = getLineEnding(ctx);

  const lines = fileText.split(/\r?\n/);
  for (let idx = 0; idx < lines.length; idx++) {
    const line = lines[idx];
    const stripped = line.trim();

    const cMatch = stripped.match(/^\/\/\s*Copyright \(c\)\s*(.*)$/);
    if (cMatch) {
      const author = cMatch[1].trim();
      authorsInfo.set(author, (authorsInfo.get(author) || 0) + 1);
    }
    const spdxMatch = stripped.match(/^\/\/\s*SPDX-License-Identifier:\s*(.*)$/);
    if (spdxMatch) spdxSet.add(spdxMatch[1].trim());

    if (stripped.startsWith('#pragma once')) continue;

    const inc = stripped.match(/^#include\s+"(.*)"/);
    if (inc) {
      const incToken = inc[1];
      const currentDir = normalizedPath.substring(0, normalizedPath.lastIndexOf('/'));
      const includedPath = joinPath(currentDir, incToken);
      if (treePathsSet.has(includedPath) && (includedPath.startsWith('Libraries/') || includedPath.startsWith('LibrariesExtra/'))) {
        const includedLib = libraryNameFromPath(includedPath);
        if (includedPath.startsWith('Libraries/Common/')) {
          content += await processFileRecursively({ path: includedPath, processedSet, ctx, targetLibrary, treePathsSet, authorsInfo, spdxSet });
        } else if (includedLib === targetLibrary) {
          content += await processFileRecursively({ path: includedPath, processedSet, ctx, targetLibrary, treePathsSet, authorsInfo, spdxSet });
        }
        continue;
      }
    }

    content += line + eol;
  }
  // Definition lists expand once per inclusion. Keep the recursion guard while visiting the file.
  if (normalizedPath.endsWith('.def.inl')) processedSet.delete(normalizedPath);
  // Match Python: trim trailing whitespace and append exactly two newlines
  content = content.replace(/\s+$/, '') + eol + eol;
  return content;
}

async function amalgamateFilesRecursively({ orderList, ctx, targetLibrary, treePathsSet, authorsInfo, spdxSet, processedSet }) {
  const processed = processedSet || new Set();
  let result = '';
  function resolveToPath(filename) {
    const relativeToLibrary = joinPath(`Libraries/${targetLibrary}`, filename);
    if (treePathsSet.has(relativeToLibrary)) return relativeToLibrary;
    if (treePathsSet.has(filename)) return filename;

    for (const p of treePathsSet) {
      if (!p.startsWith(`Libraries/${targetLibrary}/`)) continue;
      if (p.endsWith(filename)) return p;
    }
    return null;
  }
  for (const entry of orderList) {
    const resolved = resolveToPath(entry);
    if (!resolved) continue;
    result += await processFileRecursively({ path: resolved, processedSet: processed, ctx, targetLibrary, treePathsSet, authorsInfo, spdxSet });
  }
  return result;
}

function validateDependencyOrder(libraryName, dependencies) {
  const visiting = [];
  const visited = new Set();
  const order = [];

  function visit(name) {
    if (!dependencies || !dependencies[name]) {
      const chain = [...visiting, name].join(' -> ');
      throw new Error(`Unknown library dependency '${name}' while resolving ${chain}`);
    }
    if (visiting.includes(name)) {
      const cycleStart = visiting.indexOf(name);
      const cycle = [...visiting.slice(cycleStart), name].join(' -> ');
      throw new Error(`Dependency cycle detected: ${cycle}`);
    }
    if (visited.has(name)) return;

    visiting.push(name);
    for (const dependency of dependencies[name].direct_dependencies || []) {
      visit(dependency);
    }
    visiting.pop();

    visited.add(name);
    order.push(name);
  }

  visit(libraryName);

  const dependencyOrder = order.slice(0, -1);
  const expectedDependencies = new Set((dependencies[libraryName] && dependencies[libraryName].all_dependencies) || []);
  const actualDependencies = new Set(dependencyOrder);
  const missing = [...actualDependencies].filter(dep => !expectedDependencies.has(dep)).sort();
  const extra = [...expectedDependencies].filter(dep => !actualDependencies.has(dep)).sort();
  if (missing.length || extra.length) {
    const details = [];
    if (missing.length) details.push(`missing from all_dependencies: ${missing.join(', ')}`);
    if (extra.length) details.push(`extra in all_dependencies: ${extra.join(', ')}`);
    throw new Error(`Dependency metadata mismatch for ${libraryName}: ${details.join('; ')}`);
  }

  return dependencyOrder;
}

async function buildLibraryRecord({ libraryName, ctx, treePathsSet }) {
  const treeEntries = await ctx.listTree(ctx.ref);
  const treePaths = treeEntries.filter(e => e.type === 'blob').map(e => e.path);
  const localTreePathsSet = treePathsSet || new Set(treePaths);

  // Order file (optional)
  const orderPath = `${ctx.orderDir || 'Support/SingleFileLibs'}/SaneCpp${libraryName}.json`;
  let includeOrder = null;
  let implementationOrder = null;
  if (localTreePathsSet.has(orderPath)) {
    try {
      const orderText = await ctx.readFile(ctx.ref, orderPath);
      const order = JSON.parse(orderText);
      includeOrder = Array.isArray(order.includeOrder) ? order.includeOrder : [];
      implementationOrder = Array.isArray(order.implementationOrder) ? order.implementationOrder : [];
    } catch {}
  }

  // Derive default orders when order file is missing
  const libFiles = treePaths.filter(p => p.startsWith(`Libraries/${libraryName}/`) && (p.endsWith('.h') || p.endsWith('.cpp') || p.endsWith('.inl')));
  const headerFiles = includeOrder ? includeOrder : libFiles.filter(p => isPublicHeader(p, libraryName)).map(p => p.substring(p.lastIndexOf('/')+1));
  const sourceFiles = implementationOrder ? implementationOrder : libFiles.filter(p => p.endsWith('.cpp')).map(p => p.substring(p.lastIndexOf('/')+1));

  const authorsInfo = new Map();
  const spdxSet = new Set();
  const processed = new Set();
  const headers = await amalgamateFilesRecursively({ orderList: headerFiles, ctx, targetLibrary: libraryName, treePathsSet: localTreePathsSet, authorsInfo, spdxSet, processedSet: processed });
  const sources = await amalgamateFilesRecursively({ orderList: sourceFiles, ctx, targetLibrary: libraryName, treePathsSet: localTreePathsSet, authorsInfo, spdxSet, processedSet: processed });

  const headerLoc = countLoc(headers);
  const sourcesLoc = countLoc(sources);

  return {
    name: libraryName,
    data: ctx.dependencies && ctx.dependencies[libraryName] ? ctx.dependencies[libraryName] : {},
    headers,
    sources,
    authorsInfo,
    spdxSet,
    headerCodeLoc: headerLoc.code,
    headerCommentLoc: headerLoc.comments,
    sourcesCodeLoc: sourcesLoc.code,
    sourcesCommentLoc: sourcesLoc.comments,
    contentHash: await calculateContentHash(headers, sources),
  };
}

function aggregateRecords(records) {
  const authorsInfo = new Map();
  const spdxSet = new Set();
  let headerCodeLoc = 0;
  let headerCommentLoc = 0;
  let sourcesCodeLoc = 0;
  let sourcesCommentLoc = 0;

  for (const record of records) {
    for (const [author, count] of record.authorsInfo.entries()) {
      authorsInfo.set(author, (authorsInfo.get(author) || 0) + count);
    }
    for (const spdx of record.spdxSet) spdxSet.add(spdx);
    headerCodeLoc += record.headerCodeLoc;
    headerCommentLoc += record.headerCommentLoc;
    sourcesCodeLoc += record.sourcesCodeLoc;
    sourcesCommentLoc += record.sourcesCommentLoc;
  }

  return { authorsInfo, spdxSet, headerCodeLoc, headerCommentLoc, sourcesCodeLoc, sourcesCommentLoc };
}

function writeGeneratedBanner({ outputFilename, libraryName, dependencyText, versionString, statistics, authorsInfo, spdxSet, standalone, eol }) {
  const buildKind = standalone ? 'standalone single file build' : 'single file build';
  const lines = [];
  lines.push(divider().replace(/\n$/, eol));
  lines.push(`// ${outputFilename} - Sane C++ ${libraryName} Library (${buildKind})${eol}`);
  lines.push(divider().replace(/\n$/, eol));
  lines.push(`// Dependencies:       ${dependencyText}${eol}`);
  lines.push(`// Version:            ${versionString}${eol}`);
  lines.push(`// LOC header:         ${statistics.headerCodeLoc} (code) + ${statistics.headerCommentLoc} (comments)${eol}`);
  lines.push(`// LOC implementation: ${statistics.sourcesCodeLoc} (code) + ${statistics.sourcesCommentLoc} (comments)${eol}`);
  lines.push(`// Documentation:      https://pagghiu.github.io/SaneCppLibraries${eol}`);
  lines.push(`// Source Code:        https://github.com/pagghiu/SaneCppLibraries${eol}`);
  lines.push(divider().replace(/\n$/, eol));
  lines.push(`// All copyrights and SPDX information for this library (each amalgamated section has its own copyright attributions):${eol}`);
  const sortedAuthors = Array.from(authorsInfo.entries()).sort((a, b) => b[1] - a[1]);
  for (const [author] of sortedAuthors) lines.push(`// Copyright (c) ${author}${eol}`);
  if (spdxSet.size > 0) lines.push(`// SPDX-License-Identifier: ${Array.from(spdxSet).sort().join(', ')}${eol}`);
  lines.push(divider().replace(/\n$/, eol));
  return lines.join('');
}

function writeLibraryBlock({ record, embedded, eol }) {
  const libraryName = record.name;
  const macroName = macroLibraryName(libraryName);
  const includedGuard = `SANE_CPP_${macroName}_INCLUDED`;
  const contentGuard = `SANE_CPP_${macroName}_CONTENT_${record.contentHash}`;
  const defineGuard = `SANE_CPP_${macroName}_HEADER`;
  const implementationGuard = `SANE_CPP_${macroName}_IMPLEMENTATION`;
  const lines = [];

  if (embedded) {
    lines.push(divider().replace(/\n$/, eol));
    lines.push(`// Embedded SaneCpp${libraryName}.h${eol}`);
    lines.push(divider().replace(/\n$/, eol));
  }

  lines.push(`#if defined(${includedGuard}) && !defined(${contentGuard})${eol}`);
  lines.push(`#error "SaneCpp${libraryName} was already included from a different single-file version"${eol}`);
  lines.push(`#endif${eol}${eol}`);
  lines.push(`#if (defined(${defineGuard}) || defined(${implementationGuard})) && !defined(${includedGuard})${eol}`);
  lines.push(`#error "SaneCpp${libraryName} was already included without single-file content markers"${eol}`);
  lines.push(`#endif${eol}${eol}`);
  lines.push(`#if !defined(${includedGuard})${eol}`);
  lines.push(`#define ${includedGuard} 1${eol}`);
  lines.push(`#define ${contentGuard} 1${eol}`);
  lines.push(`#endif${eol}${eol}`);

  lines.push(`#if !defined(${defineGuard})${eol}`);
  lines.push(`#define ${defineGuard} 1${eol}`);
  lines.push(record.headers);
  lines.push(`${eol}#endif // ${defineGuard}${eol}`);

  if (record.sources) {
    lines.push(`#if defined(SANE_CPP_IMPLEMENTATION) && !defined(${implementationGuard})${eol}`);
    lines.push(`#define ${implementationGuard} 1${eol}`);
    lines.push(record.sources);
    lines.push(`${eol}#endif // ${implementationGuard}${eol}`);
  }

  return lines.join('');
}

function renderRegularHeader({ record, versionString, eol }) {
  const deps = record.data.all_dependencies || [];
  const outputFilename = `SaneCpp${record.name}.h`;
  const dependencyText = deps.length ? deps.map(dep => `SaneCpp${dep}.h`).join(', ') : 'None';
  const statistics = {
    headerCodeLoc: record.headerCodeLoc,
    headerCommentLoc: record.headerCommentLoc,
    sourcesCodeLoc: record.sourcesCodeLoc,
    sourcesCommentLoc: record.sourcesCommentLoc,
  };
  const lines = [];
  lines.push(writeGeneratedBanner({
    outputFilename,
    libraryName: record.name,
    dependencyText,
    versionString,
    statistics,
    authorsInfo: record.authorsInfo,
    spdxSet: record.spdxSet,
    standalone: false,
    eol,
  }));
  for (const dep of deps) lines.push(`#include "SaneCpp${dep}.h"${eol}`);
  if (deps.length) lines.push(eol);
  lines.push(writeLibraryBlock({ record, embedded: false, eol }));
  return lines.join('');
}

function renderStandaloneHeader({ record, dependencyOrder, recordsByName, versionString, eol }) {
  const orderedRecords = [...dependencyOrder, record.name].map(name => recordsByName.get(name));
  const aggregate = aggregateRecords(orderedRecords);
  const outputFilename = `SaneCpp${record.name}Standalone.h`;
  const dependencyText = dependencyOrder.length ? `Embedded: ${dependencyOrder.map(dep => `SaneCpp${dep}.h`).join(', ')}` : 'None';
  const statistics = {
    headerCodeLoc: aggregate.headerCodeLoc,
    headerCommentLoc: aggregate.headerCommentLoc,
    sourcesCodeLoc: aggregate.sourcesCodeLoc,
    sourcesCommentLoc: aggregate.sourcesCommentLoc,
  };
  const lines = [];
  lines.push(writeGeneratedBanner({
    outputFilename,
    libraryName: record.name,
    dependencyText,
    versionString,
    statistics,
    authorsInfo: aggregate.authorsInfo,
    spdxSet: aggregate.spdxSet,
    standalone: true,
    eol,
  }));
  for (const embeddedRecord of orderedRecords) {
    lines.push(writeLibraryBlock({ record: embeddedRecord, embedded: embeddedRecord.name !== record.name, eol }));
  }
  return lines.join('');
}

async function prepareBuildContext(libraryName, ctx) {
  const treeEntries = await ctx.listTree(ctx.ref);
  const treePaths = treeEntries.filter(e => e.type === 'blob').map(e => e.path);
  const treePathsSet = new Set(treePaths);
  const dependencyOrder = validateDependencyOrder(libraryName, ctx.dependencies || {});
  const recordsByName = new Map();
  for (const name of [...dependencyOrder, libraryName]) {
    recordsByName.set(name, await buildLibraryRecord({ libraryName: name, ctx, treePathsSet }));
  }
  return { dependencyOrder, recordsByName };
}

export async function buildSingleLibraryHeadersUsingContext(libraryName, ctx) {
  const { dependencyOrder, recordsByName } = await prepareBuildContext(libraryName, ctx);
  const versionString = (await ctx.getVersionString(ctx.ref)) || 'unknown';
  const eol = getLineEnding(ctx);
  const record = recordsByName.get(libraryName);
  return {
    regular: renderRegularHeader({ record, versionString, eol }),
    standalone: renderStandaloneHeader({ record, dependencyOrder, recordsByName, versionString, eol }),
  };
}

export async function buildSingleLibraryHeaderUsingContext(libraryName, ctx) {
  const treeEntries = await ctx.listTree(ctx.ref);
  const treePaths = treeEntries.filter(e => e.type === 'blob').map(e => e.path);
  const treePathsSet = new Set(treePaths);
  const record = await buildLibraryRecord({ libraryName, ctx, treePathsSet });
  const versionString = (await ctx.getVersionString(ctx.ref)) || 'unknown';
  const eol = getLineEnding(ctx);
  return renderRegularHeader({ record, versionString, eol });
}
