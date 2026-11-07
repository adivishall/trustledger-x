"""Audit probe: financial correctness, concurrency, state machine and input
handling against the DISPOSABLE instance on :18080 only."""
import os, json, re, sys, threading, urllib.request, urllib.error, uuid

S = os.environ.get('TLX_AUDIT_DIR', '.')  # folder holding audit-instance/ and probes/
HOST = 'http://127.0.0.1:18080'
BASE = HOST + '/api/v2'
tokens = json.load(open(S + '/probes/tokens.json'))
OUT = {}


def call(method, path, who=None, body=None, headers=None, raw=None, base=BASE):
    data = raw if raw is not None else (None if body is None else json.dumps(body).encode())
    req = urllib.request.Request(base + path, data=data, method=method)
    req.add_header('Content-Type', 'application/json')
    if who:
        req.add_header('Authorization', 'Bearer ' + tokens[who])
    for k, v in (headers or {}).items():
        req.add_header(k, v)
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            b = r.read()
            try:
                return r.status, json.loads(b or b'{}')
            except Exception:
                return r.status, {'raw': b[:120].decode(errors='replace')}
    except urllib.error.HTTPError as e:
        b = e.read()
        try:
            return e.code, json.loads(b)
        except Exception:
            return e.code, {'raw': b[:200].decode(errors='replace')}
    except Exception as e:
        return -1, {'exception': repr(e)}


def parallel(n, fn):
    res = [None] * n
    def run(i):
        res[i] = fn(i)
    ts = [threading.Thread(target=run, args=(i,)) for i in range(n)]
    for t in ts: t.start()
    for t in ts: t.join()
    return res


def acct(name, cur='INR'):
    st, b = call('POST', '/accounts', 'operator', {'holderName': name, 'currency': cur, 'kind': 'customer'})
    assert st == 201, (st, b)
    return b['data']['id']


def balance(acc):
    st, b = call('GET', '/accounts/' + acc, 'auditor')
    return b['data']['balanceMinor'] if 'balanceMinor' in b['data'] else b['data']


def txn(body, who='operator', headers=None):
    return call('POST', '/transactions', who, body, headers)


def get(t):
    return call('GET', '/transactions/' + t, 'auditor')[1]['data']


# --- discover account JSON shape ---------------------------------------------
a = acct('Audit A')
b = acct('Audit B')
st, detail = call('GET', '/accounts/' + a, 'auditor')
OUT['account_detail_keys'] = sorted(detail['data'].keys())

def bal(acc):
    d = call('GET', '/accounts/' + acc, 'auditor')[1]['data']
    return d['balance']['minor']

st, cr = txn({'type': 'credit', 'amount': '1000', 'currency': 'INR', 'destinationAccountId': a})
OUT['credit_small'] = (st, cr['data']['state'] if st < 300 else cr)

# --- T1 idempotency race ------------------------------------------------------
key = 'audit-' + uuid.uuid4().hex
body = {'type': 'transfer', 'amount': '10', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b}
r = parallel(20, lambda i: txn(body, headers={'Idempotency-Key': key}))
ids = {x[1]['data']['id'] for x in r if x[0] in (200, 201)}
OUT['T1_idempotency_race'] = {'statuses': sorted({x[0] for x in r}), 'distinct_txn_ids': len(ids),
                              'replayed_count': sum(1 for x in r if x[0] == 200), 'balance_b_minor': bal(b)}
st, conflict = txn(dict(body, amount='11'), headers={'Idempotency-Key': key})
OUT['T1_same_key_different_body'] = (st, conflict.get('code'))

# --- T2 double spend race ----------------------------------------------------
c = acct('Audit C'); d = acct('Audit D')
txn({'type': 'credit', 'amount': '1000', 'currency': 'INR', 'destinationAccountId': c})
r = parallel(10, lambda i: txn({'type': 'transfer', 'amount': '1000', 'currency': 'INR', 'sourceAccountId': c,
                                'destinationAccountId': d}))
OUT['T2_double_spend'] = {'states': sorted(x[1]['data']['state'] if x[0] < 300 else str(x[0]) for x in r),
                          'balance_c': bal(c), 'balance_d': bal(d)}

# --- T3 approvals, quorum, parallel execute ------------------------------------
txn({'type': 'credit', 'amount': '45000', 'currency': 'INR', 'destinationAccountId': a})
txn({'type': 'credit', 'amount': '45000', 'currency': 'INR', 'destinationAccountId': a})
st, p = txn({'type': 'transfer', 'amount': '60000', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b})
tid = p['data']['id']
OUT['T3_created'] = (st, p['data']['state'], p['data'].get('requiredApprovals'))
OUT['T3_execute_before_quorum'] = call('POST', f'/transactions/{tid}/execute', 'operator')[0]
OUT['T3_operator_approve'] = call('POST', f'/transactions/{tid}/approve', 'operator')[0]
OUT['T3_auditor_approve'] = call('POST', f'/transactions/{tid}/approve', 'auditor')[0]
OUT['T3_ap1_approve'] = call('POST', f'/transactions/{tid}/approve', 'approver1')[0]
dup = call('POST', f'/transactions/{tid}/approve', 'approver1')
OUT['T3_ap1_approve_again'] = (dup[0], dup[1].get('code'), dup[1].get('error'))
OUT['T3_after_one'] = get(tid)['state']
r = parallel(5, lambda i: call('POST', f'/transactions/{tid}/approve', 'approver2'))
OUT['T3_ap2_parallel_approves'] = sorted((x[0], x[1].get('code')) for x in r)
det = get(tid)
OUT['T3_after_quorum'] = {'state': det['state'], 'approval_rows': len(det['approvals']), 'valid': det['validApprovals']}
bal_a_before = bal(a)
r = parallel(10, lambda i: call('POST', f'/transactions/{tid}/execute', 'operator'))
det = get(tid)
OUT['T3_parallel_execute'] = {'statuses': sorted(x[0] for x in r), 'final_state': det['state'],
                              'journal_lines': len(det['journal']), 'a_delta_minor': bal(a) - bal_a_before}

# --- T4 rejection --------------------------------------------------------------
st, p = txn({'type': 'transfer', 'amount': '55000', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b})
rid = p['data']['id']
OUT['T4_reject_without_reason'] = call('POST', f'/transactions/{rid}/reject', 'approver1', {})[0]
OUT['T4_reject_with_reason'] = call('POST', f'/transactions/{rid}/reject', 'approver1', {'reason': 'audit test'})[0]
OUT['T4_approve_after_reject'] = call('POST', f'/transactions/{rid}/approve', 'approver2')[0]
OUT['T4_execute_after_reject'] = call('POST', f'/transactions/{rid}/execute', 'operator')[0]
OUT['T4_state'] = get(rid)['state']

# --- T5 amendment invalidates approvals ------------------------------------------
st, p = txn({'type': 'transfer', 'amount': '52000', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b})
mid = p['data']['id']
call('POST', f'/transactions/{mid}/approve', 'approver1')
am = call('POST', f'/transactions/{mid}/amend', 'operator', {'amount': '53000'})
OUT['T5_amend'] = (am[0], am[1]['data'].get('version') if am[0] < 300 else am[1])
call('POST', f'/transactions/{mid}/approve', 'approver2')
det = get(mid)
OUT['T5_after_amend_plus_one'] = {'state': det['state'], 'valid': det['validApprovals'], 'rows': len(det['approvals'])}
OUT['T5_amend_by_other_user_status'] = call('POST', f'/transactions/{mid}/amend', 'admin', {'amount': '1'})[0]
call('POST', f'/transactions/{mid}/approve', 'approver1')
OUT['T5_after_reapproval'] = get(mid)['state']
call('POST', f'/transactions/{mid}/cancel', 'operator', {'reason': 'audit cleanup'})

# --- T6 separation of duties with a dual-role user ---------------------------------
st, u = call('POST', '/users', 'admin', {'username': 'dualrole', 'displayName': 'Dual Role',
                                          'roles': ['operator', 'approver'], 'password': 'audit-dual-role-pass-1'})
OUT['T6_create_dual_user'] = st
st, lg = call('POST', '/auth/login', None, {'username': 'dualrole', 'password': 'audit-dual-role-pass-1'})
if st == 200:
    tokens['dual'] = lg['data']['token']
    st, p = txn({'type': 'transfer', 'amount': '51000', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b}, who='dual')
    did = p['data']['id']
    s2, e2 = call('POST', f'/transactions/{did}/approve', 'dual')
    OUT['T6_self_approve'] = (s2, e2.get('code'))
    call('POST', f'/transactions/{did}/cancel', 'dual', {'reason': 'audit cleanup'})

# --- T7 reversal / refund rules ------------------------------------------------------
st, p = txn({'type': 'transfer', 'amount': '100', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b})
oid = p['data']['id']
OUT['T7_refund_too_much'] = call('POST', f'/transactions/{oid}/refund', 'operator', {'amount': '101'})[0]
OUT['T7_refund_partial'] = call('POST', f'/transactions/{oid}/refund', 'operator', {'amount': '40'})[0]
rv = call('POST', f'/transactions/{oid}/reverse', 'operator', {})
OUT['T7_reverse_after_partial_refund'] = (rv[0], rv[1].get('code'), rv[1].get('error'))
st, p = txn({'type': 'transfer', 'amount': '100', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': b})
oid2 = p['data']['id']
r1 = call('POST', f'/transactions/{oid2}/reverse', 'operator', {})
r2 = call('POST', f'/transactions/{oid2}/reverse', 'operator', {})
OUT['T7_reverse_twice'] = (r1[0], r1[1]['data']['state'] if r1[0] < 300 else r1[1], r2[0], r2[1].get('code'))
OUT['T7_original_after_reverse'] = get(oid2)['state']
OUT['T7_original_journal_lines'] = len(get(oid2)['journal'])

# --- T8 input handling -------------------------------------------------------------------
def code(x):
    return (x[0], x[1].get('code'), (x[1].get('error') or '')[:90])
OUT['T8_malformed_json'] = code(call('POST', '/transactions', 'operator', raw=b'{"type": "credit",'))
OUT['T8_non_object'] = code(call('POST', '/transactions', 'operator', raw=b'[1,2]'))
OUT['T8_amount_sci'] = code(txn({'type': 'credit', 'amount': '1e5', 'destinationAccountId': a}))
OUT['T8_amount_3dp_inr'] = code(txn({'type': 'credit', 'amount': '1.005', 'destinationAccountId': a}))
OUT['T8_amount_negative'] = code(txn({'type': 'credit', 'amount': '-5', 'destinationAccountId': a}))
OUT['T8_amount_zero'] = code(txn({'type': 'credit', 'amount': '0', 'destinationAccountId': a}))
OUT['T8_amount_dash_only'] = code(txn({'type': 'credit', 'amount': '-', 'destinationAccountId': a}))
OUT['T8_amount_huge'] = code(txn({'type': 'credit', 'amount': '99999999999999999', 'destinationAccountId': a}))
OUT['T8_amount_number_not_string'] = code(txn({'type': 'credit', 'amount': 5, 'destinationAccountId': a}))
OUT['T8_unknown_type'] = code(txn({'type': 'teleport', 'amount': '5', 'destinationAccountId': a}))
usd = acct('Audit USD', 'USD')
OUT['T8_cross_currency_transfer'] = code(txn({'type': 'transfer', 'amount': '5', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': usd}))
OUT['T8_self_transfer'] = code(txn({'type': 'transfer', 'amount': '5', 'currency': 'INR', 'sourceAccountId': a, 'destinationAccountId': a}))
OUT['T8_missing_dest'] = code(txn({'type': 'credit', 'amount': '5'}))
OUT['T8_external_as_source'] = code(txn({'type': 'transfer', 'amount': '5', 'currency': 'INR', 'sourceAccountId': 'EXT-INR', 'destinationAccountId': a}))
OUT['T8_sqlish_search'] = call('GET', "/transactions?search=%27%20OR%201%3D1--&account=x'%22", 'auditor')[0]
OUT['T8_bad_page'] = code(call('GET', '/transactions?page=abc', 'auditor'))
OUT['T8_negative_page_size'] = code(call('GET', '/transactions?page=1&pageSize=-5', 'auditor'))
OUT['T8_huge_page_size'] = call('GET', '/transactions?page=1&pageSize=100000000', 'auditor')[0]
OUT['T8_bad_date'] = code(call('GET', '/transactions?from=2026-13-45', 'auditor'))
OUT['T8_account_id_injection'] = code(call('POST', '/accounts', 'operator', {'holderName': 'x', 'currency': 'INR', 'kind': 'customer', 'id': "../etc'"}))
OUT['T8_unknown_route'] = code(call('GET', '/nope', 'auditor'))
OUT['T8_wrong_method'] = code(call('DELETE', '/transactions', 'auditor'))
big = b'{"memo":"' + b'a' * (5 * 1024 * 1024) + b'"}'
OUT['T8_body_5MiB'] = code(call('POST', '/transactions', 'operator', raw=big))
OUT['T8_scheduled_in_past'] = code(txn({'type': 'credit', 'amount': '5', 'destinationAccountId': a, 'scheduledFor': '2020-01-01T00:00:00Z'}))
# frozen account
f = acct('Audit Frozen')
txn({'type': 'credit', 'amount': '50', 'destinationAccountId': f})
OUT['T8_freeze'] = call('POST', f'/accounts/{f}/status', 'admin', {'action': 'freeze'})[0]
OUT['T8_debit_frozen'] = code(txn({'type': 'debit', 'amount': '5', 'sourceAccountId': f}))

# --- T9 static file server traversal ---------------------------------------------------
for pth in ['/../../../../etc/passwd', '/%2e%2e/%2e%2e/%2e%2e/etc/passwd', '/..%2f..%2f..%2fetc%2fpasswd',
            '/assets/../../backend/data/tlx/demo-credentials.txt', '/%2e%2e%2f%2e%2e%2fbackend%2fdata%2ftlx%2fkeys%2forg.key']:
    st, bdy = call('GET', pth, base=HOST)
    leaked = 'root:' in json.dumps(bdy) or 'TLX-' in json.dumps(bdy)
    OUT.setdefault('T9_traversal', []).append((pth, st, 'LEAK' if leaked else 'no-leak'))

# --- T10 final reconciliation + integrity on the sandbox ----------------------------------
OUT['T10_reconciliation'] = call('GET', '/integrity/reconciliation', 'auditor')[1]['data'].get('status')
OUT['T10_integrity_full'] = call('POST', '/integrity/verify', 'auditor', {'strategy': 'full'})[1]['data'].get('status')

print(json.dumps(OUT, indent=1, default=str))
