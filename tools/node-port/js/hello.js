// The first thing node must do on InstantOS: start, run a script, print, exit 0.
console.log(`hello from Node.js ${process.version} (V8 ${process.versions.v8}, libuv ${process.versions.uv}) on ${process.platform} ${process.arch}`);
console.log(`execPath ${process.execPath}, pid ${process.pid}, cwd ${process.cwd()}`);
