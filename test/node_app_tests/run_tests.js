const assert = require('assert');
const path = require('path');
const app = require(path.resolve(__dirname, '../../data/app.js'));

function testRenderMarkdown() {
  const inStr = "This is **bold** and *italic* text";
  const out = app.renderMarkdown(inStr);
  assert.strictEqual(out, 'This is <b>bold</b> and <i>italic</i> text');
  console.log('renderMarkdown: OK');
}

function testRenderMarkdownMultiple() {
  const inStr = "A **B** C **D** and *e* *f*";
  const out = app.renderMarkdown(inStr);
  assert.strictEqual(out, 'A <b>B</b> C <b>D</b> and <i>e</i> <i>f</i>');
  console.log('renderMarkdownMultiple: OK');
}

function testJoinChunks() {
  const a = new Uint8Array([1,2]);
  const b = new Uint8Array([3]);
  const c = new Uint8Array([4,5]);
  const joined = app.joinChunks([a,b,c]);
  assert.strictEqual(joined.length, 5);
  assert.deepStrictEqual(Array.from(joined), [1,2,3,4,5]);
  console.log('joinChunks: OK');
}

function testJoinChunksWithEmpty() {
  const a = new Uint8Array([10]);
  const c = new Uint8Array([20]);
  const joined = app.joinChunks([a, undefined, c]);
  assert.strictEqual(joined.length, 2);
  assert.deepStrictEqual(Array.from(joined), [10,20]);
  console.log('joinChunksWithEmpty: OK');
}

function testChunkCount() {
  const size = 1000;
  const data = new Uint8Array(size);
  for(let i=0;i<size;i++) data[i]=i%256;
  const total = Math.ceil(data.length / app.CHUNK_SIZE);
  assert.strictEqual(total, Math.ceil(size / 220));
  console.log('chunkCount: OK');
}

function testExportsExist() {
  assert.ok(typeof app.renderMarkdown === 'function');
  assert.ok(typeof app.joinChunks === 'function');
  assert.ok(typeof app.CHUNK_SIZE === 'number');
  assert.ok(typeof app.TYPE === 'object');
  console.log('exportsExist: OK');
}

async function runAll() {
  try {
    testRenderMarkdown();
    testRenderMarkdownMultiple();
    testJoinChunks();
    testJoinChunksWithEmpty();
    testChunkCount();
    testExportsExist();
    console.log('All tests passed');
  } catch (e) {
    console.error('Test failed:', e);
    process.exit(1);
  }
}

runAll();
