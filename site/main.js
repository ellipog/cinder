// The site's domain. The install commands are built from it.
const DOMAIN = "cinder.moe";

const RELEASES = "https://github.com/ellipog/cinder/releases/latest/download/";
const SYSTEMS = ["linux", "macos", "windows"];

const ARCH_LABELS = {
  linux: { x86_64: "x86_64", arm64: "arm64" },
  macos: { arm64: "Apple silicon" },
  windows: { x86_64: "x64", arm64: "Arm64" },
};

const tabs = [...document.querySelectorAll('[role="tab"]')];
const panel = document.getElementById("install-panel");
const cmd = document.getElementById("cmd");
const copyButton = document.getElementById("copy");
const copyLabel = document.getElementById("copy-label");
const status = document.getElementById("status");
const mainLink = document.getElementById("dl-main");
const mainArch = document.getElementById("dl-main-arch");
const altLink = document.getElementById("dl-alt");

const ua = navigator.userAgent;
const platform = (navigator.userAgentData && navigator.userAgentData.platform) || navigator.platform || "";

function detectSystem() {
  const text = platform + " " + ua;
  if (/win/i.test(platform) || /windows/i.test(ua)) return "windows";
  if (/mac|iphone|ipad|ipod/i.test(text)) return "macos";
  return "linux";
}

const detected = detectSystem();
let hardwareArch = /aarch64|arm64|armv8/i.test(platform + " " + ua) ? "arm64" : null;
let current = SYSTEMS.includes(location.hash.slice(1)) ? location.hash.slice(1) : detected;

function archFor(system) {
  if (system === "macos") return "arm64";
  if (system === detected && hardwareArch) return hardwareArch;
  return "x86_64";
}

function commandFor(system) {
  return system === "windows"
    ? `irm https://${DOMAIN}/install.ps1 | iex`
    : `curl -fsSL https://${DOMAIN}/install.sh | sh`;
}

function binaryFor(system, arch) {
  return `${RELEASES}cinder-${system}-${arch}${system === "windows" ? ".exe" : ""}`;
}

function render() {
  const arch = archFor(current);
  const other = arch === "arm64" ? "x86_64" : "arm64";
  const labels = ARCH_LABELS[current];

  for (const tab of tabs) {
    const selected = tab.dataset.os === current;
    tab.setAttribute("aria-selected", String(selected));
    tab.tabIndex = selected ? 0 : -1;
    if (selected) panel.setAttribute("aria-labelledby", tab.id);
  }

  // Keep "| sh" together so a wrapped command breaks before the pipe.
  const [download, shell] = commandFor(current).split(" | ");
  const tail = document.createElement("span");
  tail.className = "nowrap";
  tail.textContent = "| " + shell;
  cmd.replaceChildren(download + " ", tail);
  mainLink.href = binaryFor(current, arch);
  mainArch.textContent = labels[arch];
  if (labels[other]) {
    altLink.hidden = false;
    altLink.href = binaryFor(current, other);
    altLink.textContent = labels[other];
    altLink.setAttribute("aria-label", `Download for ${labels[other]}`);
  } else {
    altLink.hidden = true;
  }
  resetCopy();
}

function select(system, focus) {
  current = system;
  render();
  history.replaceState(null, "", "#" + system);
  if (focus) tabs.find((tab) => tab.dataset.os === system).focus();
}

for (const tab of tabs) {
  tab.addEventListener("click", () => select(tab.dataset.os, false));
  tab.addEventListener("keydown", (event) => {
    const index = tabs.indexOf(tab);
    let next = null;
    if (event.key === "ArrowRight") next = (index + 1) % tabs.length;
    if (event.key === "ArrowLeft") next = (index - 1 + tabs.length) % tabs.length;
    if (event.key === "Home") next = 0;
    if (event.key === "End") next = tabs.length - 1;
    if (next === null) return;
    event.preventDefault();
    select(tabs[next].dataset.os, true);
  });
}

let copyTimer = 0;

function resetCopy() {
  clearTimeout(copyTimer);
  delete copyButton.dataset.copied;
  copyLabel.textContent = "Copy";
}

function copyFallback(text) {
  const area = document.createElement("textarea");
  area.value = text;
  area.setAttribute("readonly", "");
  area.style.position = "fixed";
  area.style.opacity = "0";
  document.body.append(area);
  area.select();
  const ok = document.execCommand("copy");
  area.remove();
  return ok;
}

copyButton.addEventListener("click", async () => {
  const text = commandFor(current);
  let ok = false;
  try {
    await navigator.clipboard.writeText(text);
    ok = true;
  } catch {
    ok = copyFallback(text);
  }
  if (!ok) {
    getSelection().selectAllChildren(cmd);
    status.textContent = detected === "macos" ? "Press Command+C to copy" : "Press Ctrl+C to copy";
    return;
  }
  copyButton.dataset.copied = "";
  copyLabel.textContent = "Copied";
  status.textContent = "Copied";
  clearTimeout(copyTimer);
  copyTimer = setTimeout(() => {
    resetCopy();
    status.textContent = "";
  }, 1800);
});

render();

if (navigator.userAgentData && navigator.userAgentData.getHighEntropyValues) {
  navigator.userAgentData
    .getHighEntropyValues(["architecture"])
    .then(({ architecture }) => {
      if (architecture === "arm") hardwareArch = "arm64";
      else if (architecture === "x86") hardwareArch = "x86_64";
      render();
    })
    .catch(() => {});
}
