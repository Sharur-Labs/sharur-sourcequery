// This file follows Emscripten's single-file module in a dedicated worker.
const output = [], diagnostics = [];
async function bootstrap() {
  const options = {};
  if (self.location.protocol !== 'blob:') {
    const response = await fetch('engine.wasm.gz');
    if (!response.ok) throw new Error('The local engine could not be downloaded.');
    const stream = response.body.pipeThrough(new DecompressionStream('gzip'));
    options.wasmBinary = await new Response(stream).arrayBuffer();
  }
  return createSourcequery({
    ...options,
    print: line => output.push(line),
    printErr: line => diagnostics.push(line)
  });
}
const engine = bootstrap();
let written = [];
self.onmessage = async ({data: {query, files, completionId, cursor}}) => {
  try {
    const {FS, ccall} = await engine;
    const start = performance.now();
    // Only the bundled examples determine paths. Never carry files between tours.
    for (const path of written) FS.unlink(path);
    written = [];
    for (const [filename, source] of Object.entries(files)) {
      const path = '/project/' + filename;
      FS.mkdirTree(path.slice(0, path.lastIndexOf('/')));
      FS.writeFile(path, source);
      written.push(path);
    }
    output.length = diagnostics.length = 0;
    if (query.includes('\0')) throw new Error('Remove the NUL character from the query.');
    if (completionId !== undefined) {
      const encoder = new TextEncoder();
      const decoder = new TextDecoder('utf-8', {ignoreBOM: true});
      const bytes = encoder.encode(query);
      const offset = encoder.encode(query.slice(0, cursor)).length;
      const result = JSON.parse(ccall('sq_complete', 'string', ['string', 'number'], [query, offset]));
      // The index uses UTF-8 byte offsets. The textarea uses UTF-16 code units.
      const toTextOffset = end => decoder.decode(bytes.subarray(0, end)).length;
      result.begin = toTextOffset(result.begin);
      result.end = toTextOffset(result.end);
      postMessage({completionId, ...result});
      return;
    }
    const code = ccall('sq_query', 'number', ['string'], [query]);
    postMessage({code, output: output.join('\n'), diagnostic: diagnostics.join('\n'),
                 ms: performance.now() - start});
  } catch (error) {
    postMessage({completionId, fatal: String(error)});
  }
};
