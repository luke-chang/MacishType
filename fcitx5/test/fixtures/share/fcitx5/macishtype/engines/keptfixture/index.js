// Counts typed keys on `this`. Deactivate leaves an instance's own state
// alone, so the count carries over to the context's next activate.
export default class {
  constructor() {
    this.count = 0;
    console.log("kept constructed");
  }
  activate() {
    console.log(`kept activate count=${this.count}`);
  }
  handleKey(event) {
    if (event.key === "a") {
      this.count += 1;
      event.commit(String(this.count));
      return true;
    }
    return false;
  }
}
