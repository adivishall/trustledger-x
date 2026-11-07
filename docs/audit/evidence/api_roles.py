"""Audit probe: role x route authorization matrix against the DISPOSABLE
instance on :18080 (never the live demo on :8080)."""
import os, json, re, sys, urllib.request, urllib.error

S = os.environ.get('TLX_AUDIT_DIR', '.')  # folder holding audit-instance/ and probes/
BASE = 'http://127.0.0.1:18080/api/v2'
assert ':18080' in BASE

ROLE_PERMS = {
    'admin': {'manage_users', 'manage_policy', 'open_account', 'manage_accounts', 'view_transactions', 'verify_integrity',
              'run_forensics', 'export_evidence', 'manage_devices', 'resolve_conflicts', 'view_audit', 'view_analytics',
              'manage_disputes'},
    'operator': {'open_account', 'create_transaction', 'execute_transaction', 'view_transactions', 'manage_disputes',
                 'export_evidence', 'manage_devices', 'view_analytics'},
    'approver1': {'approve_transaction', 'view_transactions', 'view_analytics', 'resolve_conflicts'},
    'auditor': {'view_transactions', 'verify_integrity', 'run_forensics', 'export_evidence', 'view_audit', 'view_analytics'},
}


def call(method, path, token=None, body=None, headers=None):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(BASE + path, data=data, method=method)
    req.add_header('Content-Type', 'application/json')
    if token:
        req.add_header('Authorization', 'Bearer ' + token)
    for k, v in (headers or {}).items():
        req.add_header(k, v)
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, json.loads(r.read() or b'{}')
    except urllib.error.HTTPError as e:
        raw = e.read()
        try:
            return e.code, json.loads(raw)
        except Exception:
            return e.code, {'raw': raw[:200].decode(errors='replace')}


def creds():
    out = {}
    for line in open(S + '/audit-instance/tlx/demo-credentials.txt'):
        m = re.match(r'\s*(\w+)\s+(TLX-[0-9a-f]+)', line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def snake(p):
    return re.sub(r'(?<!^)([A-Z])', r'_\1', p).lower()


def main():
    c = creds()
    tokens = {}
    for user in ['admin', 'operator', 'approver1', 'approver2', 'auditor']:
        st, body = call('POST', '/auth/login', body={'username': user, 'password': c[user]})
        assert st == 200, (user, st)
        tokens[user] = body['data']['token']
    routes = json.load(open(S + '/probes/routes.json'))
    results = []
    unauth_failures, authz_failures, over_denied = [], [], []
    for r in routes:
        path = re.sub(r':\w+', 'AUDIT-NONEXISTENT', r['path'])
        if r['path'] in ('/auth/logout', '/auth/login'):
            continue
        # unauthenticated
        if r['kind'] != 'add':
            st, _ = call(r['method'], path, None, {} if r['method'] != 'GET' else None)
            if st != 401:
                unauth_failures.append((r['method'], r['path'], st))
        for role, perms in ROLE_PERMS.items():
            st, body = call(r['method'], path, tokens[role], {} if r['method'] != 'GET' else None)
            if r['kind'] == 'addProtected':
                allowed = snake(r['perm']) in perms
            else:
                allowed = True
            results.append((r['method'], r['path'], role, st))
            if not allowed and st != 403:
                authz_failures.append((r['method'], r['path'], role, st, body.get('code')))
            if allowed and st == 403:
                over_denied.append((r['method'], r['path'], role, body.get('error')))
    # bad token / tampered token
    st_bad, _ = call('GET', '/overview', tokens['operator'][:-2] + '00')
    print(json.dumps({
        'routes_probed': len(routes) - 2,
        'role_route_calls': len(results),
        'unauthenticated_not_401': unauth_failures,
        'forbidden_role_not_403': authz_failures,
        'allowed_role_got_403': over_denied,
        'tampered_token_status': st_bad,
    }, indent=1))
    json.dump(results, open(S + '/probes/api_roles_results.json', 'w'))
    json.dump(tokens, open(S + '/probes/tokens.json', 'w'))


main()
