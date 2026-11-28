import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
require(process.env.MAKEFUN_NATIVE);
