# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks which CUPS printer states make canon-ivec-notify pop up."""
import importlib.machinery
import importlib.util
import os
import sys

path = os.path.join(os.path.dirname(__file__), '..', 'scripts', 'canon-ivec-notify')
loader = importlib.machinery.SourceFileLoader('notify', path)
spec = importlib.util.spec_from_loader('notify', loader)
n = importlib.util.module_from_spec(spec)
loader.exec_module(n)

cases = [
    ({'printer-state': 'processing', 'printer-state-reasons': 'media-empty-error'}, ['media-empty']),
    ({'printer-state': 'processing', 'printer-state-reasons': 'media-jam-error,other-warning'}, ['media-jam', 'other']),
    ({'printer-state': 'idle', 'printer-state-reasons': 'none'}, []),
    ({'printer-state': 'idle', 'printer-state-reasons': 'media-empty-warning'}, []),
    ({'printer-state': 'processing', 'printer-state-reasons': 'marker-supply-low-warning'}, []),
    ({'printer-state': 'stopped', 'printer-state-reasons': 'paused'}, ['paused']),
    ({'printer-state': 'stopped', 'printer-state-reasons': 'none'}, ['paused']),
    ({'printer-state': 'processing', 'printer-state-reasons': 'door-open-report'}, []),
]
bad = 0
for st, want in cases:
    got = n.problems(st)
    if got != want:
        print(f'FAIL notify {st} -> {got}, want {want}')
        bad += 1
if n.preview_job({'printer-state-message': 'Job 42: print preview ready (2 pages).'}) != '42':
    print('FAIL notify preview_job')
    bad += 1
if n.flip_job({'printer-state-message': 'Job 7: front sides sent.'}) != '7':
    print('FAIL notify flip_job')
    bad += 1

# Verify Cancel and close dismiss the alert key so it does not re-pop every poll
import io
class _FakeProc:
    def __init__(self, out):
        self.stdout = io.StringIO(out)
    def poll(self):
        return 0
    def terminate(self):
        pass

orig_run = n.subprocess.run
n.subprocess.run = lambda *a, **k: None
try:
    p = n.Popup('Canon_G650')
    p._wait(_FakeProc('42\ncancel\n'), 'media-empty,media-needed')
    if not {'media-empty', 'media-needed'}.issubset(p.dismissed):
        print('FAIL notify cancel did not dismiss all active reasons')
        bad += 1
    p._wait(_FakeProc('43\n\n'), 'media-jam')
    if 'media-jam' not in p.dismissed:
        print('FAIL notify close did not dismiss alert')
        bad += 1
finally:
    n.subprocess.run = orig_run

if not bad:
    print('PASS notifier state mapping')
sys.exit(1 if bad else 0)
