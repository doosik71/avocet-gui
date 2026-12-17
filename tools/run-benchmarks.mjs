import { readdirSync, readFileSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { join } from 'node:path';
import { checkedAvocet, root, targetDirectory } from './avocet.mjs';

const args = new Set(process.argv.slice(2));
const ciMode = args.has('--ci');

// Thresholds aligned with docs/milestone.md performance targets.
// Startup (<= 200 ms), idle redraws (== 0), and RSS (<= 60 MB) are enforced strictly.
// Cranelift debug + CPU software rendering ceilings catch regressions on shared CI runners
// until Avocet LLVM --release codegen is stabilized for gui.
const LIMITS = {
    startupMs: 200,
    idleRedraws: 0,
    rssMb: 60,
    table100kAvgMs: ciMode ? 35 : 20,
    node1000AvgMs: ciMode ? 80 : 40,
};

function checkZeroExternFn() {
    const srcDir = join(root, 'src');
    const matches = [];
    for (const entry of readdirSync(srcDir, { withFileTypes: true })) {
        if (!entry.isFile() || !entry.name.endsWith('.avo')) continue;
        const text = readFileSync(join(srcDir, entry.name), 'utf8');
        const lines = text.split(/\r?\n/);
        for (let i = 0; i < lines.length; i++) {
            if (/\bpub\s+extern\s+fn\b/.test(lines[i])) {
                matches.push(`src/${entry.name}:${i + 1}: ${lines[i].trim()}`);
            }
        }
    }
    if (matches.length > 0) {
        throw new Error(`Found remaining pub extern fn declarations:\n${matches.join('\n')}`);
    }
    return 0;
}

function runBinary(exe, binArgs, extraEnv = {}) {
    const res = spawnSync(exe, binArgs, {
        cwd: root,
        encoding: 'utf8',
        env: { ...process.env, ...extraEnv },
        maxBuffer: 16 * 1024 * 1024,
    });
    if (res.error) throw res.error;
    if (res.status !== 0) {
        throw new Error(`${exe} ${binArgs.join(' ')} failed (${res.status}):\n${res.stdout}\n${res.stderr}`);
    }
    return res.stdout;
}

function parseKeyValues(line) {
    const out = {};
    for (const token of line.trim().split(/\s+/)) {
        const eq = token.indexOf('=');
        if (eq > 0) {
            out[token.slice(0, eq)] = Number(token.slice(eq + 1));
        }
    }
    return out;
}

const failures = [];
function assertMetric(name, actual, limit, unit, pass) {
    const status = pass ? 'PASS' : 'FAIL';
    console.log(`[${status}] ${name}: ${actual}${unit} (limit: ${limit}${unit})`);
    if (!pass) failures.push(`${name}: got ${actual}${unit}, limit ${limit}${unit}`);
}

console.log(`=== Avocet GUI Performance & Memory Regression Suite (${ciMode ? 'CI' : 'local'}) ===`);

const externCount = checkZeroExternFn();
assertMetric('pub extern fn in src/', externCount, 0, '', externCount === 0);

const workDir = targetDirectory('bench-');
const ext = process.platform === 'win32' ? '.exe' : '';
const m6Exe = join(workDir, `m6_bench${ext}`);
const m9Exe = join(workDir, `m9_bench${ext}`);

checkedAvocet(['build', join(root, 'examples', 'm6'), '-o', m6Exe]);
checkedAvocet(['build', join(root, 'examples', 'm9'), '-o', m9Exe]);

// 1. README-equivalent startup & Peak RSS (CPU renderer for deterministic memory check).
const rssOut = runBinary(m9Exe, ['--rss'], { AVOCET_GUI_RENDERER: 'cpu' });
const rssLine = rssOut.split(/\r?\n/).find((l) => l.startsWith('m9_rss '));
if (!rssLine) throw new Error(`Missing m9_rss output:\n${rssOut}`);
const rssMetrics = parseKeyValues(rssLine);
const startupMs = Number((rssMetrics.startup_us / 1000).toFixed(2));
assertMetric('README first frame (CPU)', startupMs, LIMITS.startupMs, ' ms', startupMs <= LIMITS.startupMs);
if (rssMetrics.rss_kb > 0) {
    const rssMb = Number((rssMetrics.rss_kb / 1024).toFixed(2));
    assertMetric('README Peak RSS (CPU)', rssMb, LIMITS.rssMb, ' MB', rssMb <= LIMITS.rssMb);
} else {
    console.log('[INFO] Peak RSS via /proc/self/status is Linux-only; skipped on this OS.');
}

// 2. 100,000-row virtualized table scroll benchmark (60 frames).
const m9Out = runBinary(m9Exe, ['--bench'], { AVOCET_GUI_RENDERER: 'cpu' });
const m9Line = m9Out.split(/\r?\n/).find((l) => l.startsWith('m9_bench '));
if (!m9Line) throw new Error(`Missing m9_bench output:\n${m9Out}`);
const m9Metrics = parseKeyValues(m9Line);
const tableAvgMs = Number((m9Metrics.table_100k_avg_us / 1000).toFixed(2));
const tableMaxMs = Number((m9Metrics.table_100k_max_us / 1000).toFixed(2));
assertMetric('100k-row virtual table avg scroll frame', tableAvgMs, LIMITS.table100kAvgMs, ' ms', tableAvgMs <= LIMITS.table100kAvgMs);
console.log(`[INFO] 100k-row virtual table max frame: ${tableMaxMs} ms (dropped >16.67ms: ${m9Metrics.table_100k_dropped}/${m9Metrics.table_100k_frames})`);
assertMetric('Idle redraws (m9)', m9Metrics.idle_redraws, LIMITS.idleRedraws, '', m9Metrics.idle_redraws === LIMITS.idleRedraws);

// 3. 1,000-node single-node change benchmark (examples/m6 --bench).
const m6Out = runBinary(m6Exe, ['--bench'], { AVOCET_GUI_RENDERER: 'cpu' });
const m6FirstMatch = m6Out.match(/readme_first_frame_ms:\s*([0-9.]+)/);
const m6SingleMatch = m6Out.match(/single_node_change_avg_ms[^:]*:\s*([0-9.]+)/);
const m6IdleMatch = m6Out.match(/idle_redraws:\s*([0-9]+)/);
if (!m6FirstMatch || !m6SingleMatch || !m6IdleMatch) {
    throw new Error(`Unexpected m6 --bench output:\n${m6Out}`);
}
const m6FirstMs = Number(m6FirstMatch[1]);
const m6SingleMs = Number(m6SingleMatch[1]);
const m6Idle = Number(m6IdleMatch[1]);
assertMetric('M6 README first frame (CPU)', m6FirstMs, LIMITS.startupMs, ' ms', m6FirstMs <= LIMITS.startupMs);
assertMetric('1,000-node single-change avg (Cranelift debug CPU)', m6SingleMs, LIMITS.node1000AvgMs, ' ms', m6SingleMs <= LIMITS.node1000AvgMs);
assertMetric('Idle redraws (m6)', m6Idle, LIMITS.idleRedraws, '', m6Idle === LIMITS.idleRedraws);

if (failures.length > 0) {
    console.error(`\nRegression failures (${failures.length}):\n- ${failures.join('\n- ')}`);
    process.exitCode = 1;
} else {
    console.log('\nAll performance and memory regression checks passed.');
}
