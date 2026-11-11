// A body method reads data.txt when it is called, so the test changes the
// file between fetch() and the reads. `replaced` is read once after an edit;
// `deleted` is read while the file is gone and, the failure having unlocked
// its body, again once the file is back.
let replaced = null;
let deleted = null;
Promise.all([fetch("./data.txt"), fetch("./data.txt")])
  .then(([first, second]) => {
    replaced = first;
    deleted = second;
    console.log("fetchbody ready");
  })
  .catch((error) => console.log(`fetchbody failed msg=${error.message}`));

function report(label, response) {
  if (!response) {
    console.log(`fetchbody ${label} has no response`);
    return;
  }
  response.text().then(
    (text) => console.log(`fetchbody ${label} text=${text.trim()}`),
    (error) => console.log(`fetchbody ${label} rejected ${error.constructor.name} msg=${error.message}`));
}

export default class {
  handleKey(event) {
    if (event.key === "r") report("replaced", replaced);
    if (event.key === "d") report("deleted", deleted);
    return false;
  }
}
