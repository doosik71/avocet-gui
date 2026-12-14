import { avocet } from './avocet.mjs';

try {
    const options = { stdio: 'inherit' };
    const version = avocet(['--version'], options);
    process.exitCode = version.status === 0
        ? (avocet(['test', '--manifest-path', 'tests/prerequisite/Avocet.toml'], options).status ?? 1)
        : 1;
} catch (error) {
    console.error(error.message);
    process.exitCode = 1;
}
