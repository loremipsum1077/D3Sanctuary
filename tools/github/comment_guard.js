// Deletes issue comments that ask readers to download and run code (malware spam), and warns
// on issues whose text does. Run by .github/workflows/comment-guard.yml with the event in
// GITHUB_EVENT_PATH and a token in GITHUB_TOKEN. People with write access are never checked.
const fs = require('fs');
const { suspicious } = require('./suspicious_commands.js');

const TRUSTED = new Set(['OWNER', 'MEMBER', 'COLLABORATOR']);
const RULE = 'This project only ever asks you to start D3TownPortal or run its own programs (for example ' +
  '`d3sanctuary play` or `Build-GameServer.cmd`), never to download and run anything else.';
const WARNING = '**Warning:** a comment here was deleted because it asked readers to download and run a command. ' +
  'Never paste commands from comments into PowerShell or a terminal. ' + RULE;
const ISSUE_WARNING = '**Warning:** this issue contains a command that downloads and runs code from the internet. ' +
  'Don\'t run it. ' + RULE;

async function api(path, method, body) {
  const r = await fetch(`https://api.github.com${path}`, {
    method,
    headers: {
      Authorization: `Bearer ${process.env.GITHUB_TOKEN}`,
      Accept: 'application/vnd.github+json',
      'Content-Type': 'application/json',
    },
    body: body ? JSON.stringify(body) : undefined,
  });
  const text = await r.text();
  if (!r.ok) throw new Error(`${method} ${path}: ${r.status} ${text}`);
  return text ? JSON.parse(text) : null;
}

async function main() {
  const event = JSON.parse(fs.readFileSync(process.env.GITHUB_EVENT_PATH, 'utf8'));
  const repo = event.repository.full_name;
  const issue = event.issue;
  const comment = event.comment;
  const item = comment || issue;
  if (!item || TRUSTED.has(item.author_association)) return;
  const text = comment ? comment.body : `${issue.title}\n${issue.body || ''}`;
  const match = suspicious(text);
  if (!match) return;
  console.log(`suspicious ${comment ? 'comment ' + comment.id : 'issue #' + issue.number} by ${item.user.login}: ${match}`);
  if (comment) {
    // Deleted, so nobody sees the command (people watching the issue may still have had it by
    // email). If deleting fails, it is at least hidden as spam.
    try {
      await api(`/repos/${repo}/issues/comments/${comment.id}`, 'DELETE');
    } catch (e) {
      console.error(`delete failed, hiding instead: ${e.message}`);
      await api('/graphql', 'POST', {
        query: 'mutation($id: ID!) { minimizeComment(input: {subjectId: $id, classifier: SPAM}) { minimizedComment { isMinimized } } }',
        variables: { id: comment.node_id },
      });
    }
    await api(`/repos/${repo}/issues/${issue.number}/comments`, 'POST', { body: WARNING });
  } else {
    await api(`/repos/${repo}/issues/${issue.number}/comments`, 'POST', { body: ISSUE_WARNING });
  }
}

main().catch((e) => {
  console.error(e.message);
  process.exit(1);
});
