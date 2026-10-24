// Error.prepareStackTrace here builds a stack that starts with the message,
// the way V8 formats one; the host's report of the load failure must still
// print the message only once.
Error.prepareStackTrace = (error, frames) =>
  [String(error), ...frames.map((frame) => `    at ${frame.getFunctionName()}`)]
    .join("\n");

function inner() {
  throw new Error("prepared boom");
}
inner();

export default class {}
