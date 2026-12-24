// Patterns for comments that ask readers to download and run code, as malware spam on
// issues does (for example `iex (irm "...")` pasted into PowerShell). Used by
// .github/workflows/comment-guard.yml; test with `node tools/github/test_suspicious_commands.js`.
//
// Our own instructions run the programs in this project (`d3sanctuary play`,
// `Build-GameServer.cmd`), which none of these match: each pattern needs something that fetches
// from the internet and runs it, or a hidden (encoded) command.
const PATTERNS = [
  // PowerShell: run what was downloaded (iex/Invoke-Expression next to a web request).
  /\b(iex|invoke-expression)\b[\s\S]{0,200}\b(irm|iwr|invoke-restmethod|invoke-webrequest|downloadstring|downloadfile|net\.webclient|start-bitstransfer)\b/i,
  /\b(irm|iwr|invoke-restmethod|invoke-webrequest|downloadstring)\b[\s\S]{0,200}\|\s*(iex|invoke-expression)\b/i,
  // PowerShell with a hidden command.
  /\b(powershell|pwsh)(\.exe)?\b[^\n]{0,200}\s-(e|ec|enc|encodedcommand)\s+[A-Za-z0-9+\/=]{16,}/i,
  // Shell: download and pipe into an interpreter.
  /\b(curl|wget)\b[^\n|]{0,300}\|\s*(sudo\s+)?(ba|z|da|k)?sh\b/i,
  /\b(curl|wget)\b[^\n|]{0,300}\|\s*(sudo\s+)?(python3?|perl|ruby|node)\b/i,
  /\b(ba|z)?sh\s+(-c\s+)?["']?\$\(\s*(curl|wget)\b/i,
  // Windows tools often used to fetch and run payloads.
  /\bmshta(\.exe)?\s+["']?(https?:|vbscript:|javascript:)/i,
  /\bcertutil(\.exe)?\b[^\n]{0,100}-urlcache\b/i,
  /\bbitsadmin(\.exe)?\b[^\n]{0,100}\/transfer\b/i,
  /\bregsvr32(\.exe)?\b[^\n]{0,100}\/i:\s*["']?https?:/i,
  /\brundll32(\.exe)?\b[^\n]{0,200}https?:/i,
];

function suspicious(text) {
  if (!text) return null;
  for (const p of PATTERNS) {
    const m = text.match(p);
    if (m) return m[0];
  }
  return null;
}

module.exports = { suspicious, PATTERNS };
