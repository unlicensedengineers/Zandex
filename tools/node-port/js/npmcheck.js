// After `npm install --prefix /tmp/proj is-number`: the package is there and loads.
const fs = require("fs");
const pkg = JSON.parse(fs.readFileSync("/tmp/proj/node_modules/is-number/package.json", "utf8"));
const isNumber = require("/tmp/proj/node_modules/is-number");
if (isNumber(5) !== true || isNumber("x") !== false) throw new Error("is-number gives wrong answers");
console.log("is-number " + pkg.version + " installed by npm");
console.log("NPM_OK");
