const output = document.getElementById("result");

try {
  const response = await window.nativeCall("system.platform");
  output.textContent = JSON.stringify(response, null, 2);
} catch (error) {
  output.textContent = error instanceof Error ? error.message : String(error);
}
