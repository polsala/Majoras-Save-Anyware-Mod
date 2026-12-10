# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Verify exact private-style checkout with disposable SHA-1 and SHA-256 repositories."""

import base64
import http.server
import os
from pathlib import Path
import subprocess
import tempfile
import threading
from urllib.parse import urlsplit
import yaml

workflow = yaml.load(Path('.github/workflows/build.yml').read_text(), Loader=yaml.BaseLoader)
assert set(workflow['on']) == {'push', 'pull_request', 'workflow_dispatch', 'workflow_call'}
assert workflow['permissions'] == {'contents': 'read'}
assert workflow['env']['SA_BUILD_SHA'] == '${{ inputs.build_sha || github.sha }}'
jobs = [job['steps'][0] for job in workflow['jobs'].values()]
assert all(job['env']['GITHUB_TOKEN'] == '${{ github.token }}' for job in jobs)
assert jobs[0]['run'] == jobs[1]['run']
assert any(step.get('env', {}).get('SA_RELEASE_COMMIT') == '${{ env.SA_BUILD_SHA }}'
           for step in workflow['jobs']['linux']['steps'])
assert 'git_commit -cne $env:SA_BUILD_SHA' in workflow['jobs']['windows-storage']['steps'][-1]['run']
release = yaml.load(Path('.github/workflows/release.yml').read_text(), Loader=yaml.BaseLoader)
assert list(release['on']) == ['workflow_dispatch']
assert list(release['on']['workflow_dispatch']['inputs']) == ['version']
assert release['jobs']['build']['with']['build_sha'] == '${{ needs.prepare.outputs.commit }}'
assert release['jobs']['publish']['needs'] == ['prepare', 'build']
assert release['jobs']['publish']['env']['SA_RELEASE_COMMIT'] == '${{ needs.prepare.outputs.commit }}'
assert release['jobs']['publish']['steps'][1]['with']['artifact-ids'] == "${{ needs.build.outputs.artifact_id || '0' }}"
release_checkout = release['jobs']['prepare']['steps'][0]['run']
assert release_checkout == release['jobs']['publish']['steps'][0]['run']
for workflow_file in (workflow, release):
    for job in workflow_file['jobs'].values():
        for step in job.get('steps', []):
            if 'run' in step and step.get('shell', 'bash') == 'bash':
                subprocess.run(['bash', '-n'], input=step['run'], text=True, check=True)
credential = 'unit-test-fake-credential'
header = 'Basic ' + base64.b64encode(f'x-access-token:{credential}'.encode()).decode()

def git(*args, cwd=None):
    return subprocess.check_output(['git', *args], cwd=cwd, stderr=subprocess.STDOUT).decode().strip()

with tempfile.TemporaryDirectory() as root:
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass
        def request(self):
            if self.headers.get('Authorization') != header:
                self.send_response(401)
                self.send_header('WWW-Authenticate', 'Basic realm="fake-private"')
                self.end_headers()
                return
            route = urlsplit(self.path)
            environment = dict(os.environ, GIT_PROJECT_ROOT=root, GIT_HTTP_EXPORT_ALL='1',
                               PATH_INFO=route.path, QUERY_STRING=route.query, REQUEST_METHOD=self.command,
                               CONTENT_TYPE=self.headers.get('Content-Type', ''),
                               CONTENT_LENGTH=self.headers.get('Content-Length', '0'))
            body = self.rfile.read(int(environment['CONTENT_LENGTH']))
            reply = subprocess.run(['git', 'http-backend'], input=body, env=environment, capture_output=True, check=True).stdout
            raw_headers, payload = reply.split(b'\r\n\r\n', 1)
            headers = dict(line.split(': ', 1) for line in raw_headers.decode().split('\r\n'))
            self.send_response(int(headers.pop('Status', '200 OK').split()[0]))
            for key, value in headers.items():
                self.send_header(key, value)
            self.end_headers()
            self.wfile.write(payload)
        do_GET = request
        do_POST = request

    with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as httpd:
        worker = threading.Thread(target=httpd.serve_forever)
        worker.start()
        try:
            for fmt in ('sha1', 'sha256'):
                folder = Path(root) / fmt
                repo = folder / 'internal.git'
                git('init', '--bare', '--initial-branch=main', f'--object-format={fmt}', str(repo))
                git('config', 'uploadpack.allowReachableSHA1InWant', 'true', cwd=repo)
                src = folder / 'source'
                git('init', f'--object-format={fmt}', str(src))
                git('-c', 'user.email=test@example.com', '-c', 'user.name=Test', 'commit', '--allow-empty', '-m', 'Exact trigger', cwd=src)
                sha = git('rev-parse', 'HEAD', cwd=src)
                git('-c', 'user.email=test@example.com', '-c', 'user.name=Test', 'commit', '--allow-empty', '-m', 'Newer commit', cwd=src)
                latest = git('rev-parse', 'HEAD', cwd=src)
                git('push', str(repo), 'HEAD:refs/heads/main', f'{sha}:refs/pull/12/merge', cwd=src)
                env = dict(os.environ, GITHUB_SHA=latest, SA_BUILD_SHA=sha, GITHUB_TOKEN=credential,
                           GITHUB_SERVER_URL=f'http://127.0.0.1:{httpd.server_port}', GITHUB_REPOSITORY=f'{fmt}/internal')
                clean = folder / 'checkout'
                clean.mkdir()
                good = subprocess.run(['bash', '-c', jobs[0]['run']], env=env, cwd=clean, capture_output=True, text=True)
                assert good.returncode == 0, good.stderr
                assert credential not in good.stderr+good.stdout and header not in good.stderr+good.stdout
                assert git('rev-parse', 'HEAD', cwd=clean) == sha and git('rev-parse', '--abbrev-ref', 'HEAD', cwd=clean) == 'HEAD'
                assert not git('config', '--local', '--list', cwd=clean).count('extraheader')
                bad = subprocess.run(['bash', '-c', jobs[1]['run']], env=dict(env,GITHUB_TOKEN='wrong'), cwd=clean,
                                     capture_output=True, text=True)
                assert bad.returncode != 0 and credential not in bad.stderr+bad.stdout

                clean = folder / 'release'
                clean.mkdir()
                env = dict(env, GITHUB_SHA=sha, GH_TOKEN=credential, SA_RELEASE_COMMIT=latest)
                good = subprocess.run(['bash', '-c', release_checkout], env=env, cwd=clean,
                                      capture_output=True, text=True)
                assert good.returncode == 0, good.stderr
                assert credential not in good.stderr+good.stdout and header not in good.stderr+good.stdout
                assert git('rev-parse', 'HEAD', cwd=clean) == latest
                assert 'extraheader' not in git('config', '--local', '--list', cwd=clean)
                bad = subprocess.run(['bash', '-c', release_checkout], env=dict(env, SA_RELEASE_COMMIT=sha), cwd=clean,
                                     capture_output=True, text=True)
                assert bad.returncode != 0 and 'main changed' in bad.stderr
                print(fmt, 'authenticated build and release checkouts passed, invalid credentials and stale main rejected')
        finally:
            httpd.shutdown()
            worker.join()
