import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
try {
  require('./d.node');
} catch {
  require('./s.cjs');
}
