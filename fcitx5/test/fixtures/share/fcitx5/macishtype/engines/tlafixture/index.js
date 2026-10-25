// Top-level await on fetch, which the contract does not support: the read
// settles on a later loop turn, so the module is still pending when the load
// has to hand over the engine class, and the load fails.
const index = await fetch("./index.json").then((response) => response.json());
const table = await fetch(index.next).then((response) => response.json());
console.log(`tla loaded entries=${Object.keys(table).length}`);

export default class {}
