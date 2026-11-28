import { createRequire } from 'node:module';

const inputDirectory = process.env.MAKEFUN_INPUT_DIR ?? '/input';
const outputDirectory = process.env.MAKEFUN_OUTPUT_DIR ?? '/output';
const { runCases } = createRequire(import.meta.url)('./diff.node');
runCases(`${inputDirectory}/cases.json`, `${outputDirectory}/answers.json`);
