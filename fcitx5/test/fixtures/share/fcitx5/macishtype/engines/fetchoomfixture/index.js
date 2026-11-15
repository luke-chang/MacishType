// The ballast leaves too little of the heap for oversized.bin, which the test
// generates beside this file; it is never written, so its pages stay
// untouched. Building either body must fail and unlock it: once the ballast
// is dropped, asking again succeeds. huge.bin, also generated, is larger
// than the whole heap: both body methods reject without reading it.
let ballast = new ArrayBuffer(496 * 1024 * 1024);

function attempt(label, read) {
  return read().then(
    (body) => console.log(`fetchoom ${label} loaded length=${body.byteLength ?? body.length}`),
    (error) => console.log(`fetchoom ${label} rejected ${error.constructor.name} msg=${error.message}`));
}

Promise.all([fetch("./oversized.bin"), fetch("./oversized.bin"), fetch("./huge.bin")])
  .then(async ([forBytes, forText, huge]) => {
    await attempt("bytes", () => forBytes.arrayBuffer());
    await attempt("text", () => forText.text());
    await attempt("huge-bytes", () => huge.arrayBuffer());
    await attempt("huge-text", () => huge.text());
    ballast = null;
    await attempt("bytes", () => forBytes.arrayBuffer());
    await attempt("text", () => forText.text());

    // Reads asked for together, each larger than what the host reads ahead
    // at once: they go one at a time, and every one loads, in call order.
    const responses = await Promise.all(
      Array.from({ length: 4 }, () => fetch("./oversized.bin")));
    const order = [];
    await Promise.all(responses.map((response, index) =>
      response.arrayBuffer().then(() => order.push(index))));
    console.log(`fetchoom together loaded order=${order.join(",")}`);
  })
  .catch((error) => console.log(`fetchoom failed ${error.constructor.name} msg=${error.message}`));

export default class {
  handleKey() {
    return false;
  }
}
