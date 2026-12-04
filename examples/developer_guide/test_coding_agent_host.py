"""Offline checks for the optional host; no local model or response payloads needed."""
import ast
from pathlib import Path
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer

import run_bonsai_coding_agent as host


class HostTests(unittest.TestCase):
    def test_only_the_fixture_arithmetic_is_executable(self):
        for source in (host.BROKEN, 'def add(a, b):\n    return a + b\n'):
            self.assertIsInstance(host.valid_fixture(source), ast.Module)
        for source in ('import os\n' + host.BROKEN,
                'def add(a, b):\n    return __import__("os").getcwd()\n',
                'def add(a, b=print("effect")):\n    return a + b\n',
                '@print("effect")\ndef add(a, b):\n    return a + b\n'):
            with self.assertRaises(ValueError):
                host.valid_fixture(source)

    def test_closed_model_action_shapes(self):
        self.assertEqual(host.decision({'action': 'run_tests'}), 'DECISION run_tests - - -')
        for value in ({'action': 'shell', 'command': 'anything'},
                {'action': 'run_tests', 'path': 'calculator.py'},
                {'action': 'read_file', 'path': 123},
                {'action': 'finish', 'summary': 'x' * 4097}):
            with self.assertRaises(ValueError):
                host.decision(value)

    def test_real_edit_and_test_results(self):
        # The caller supplies a repository-local test directory; no user files are used.
        with tempfile.TemporaryDirectory(dir=TEST_ROOT) as directory:
            workspace = Path(directory)
            target = workspace / 'calculator.py'
            target.write_text(host.BROKEN, encoding='utf-8')
            self.assertFalse(host.tool(workspace, ['TOOL', 'run_tests', '-', '-', '-'])[0])
            fields = ['TOOL', 'replace_text', host.token('calculator.py'),
                host.token('return a - b'), host.token('return a + b')]
            self.assertTrue(host.tool(workspace, fields)[0])
            self.assertTrue(host.tool(workspace, ['TOOL', 'run_tests', '-', '-', '-'])[0])
            original = target.read_bytes()
            with self.assertRaises(ValueError):
                host.tool(workspace, ['TOOL', 'replace_text', host.token('calculator.py'),
                    host.token('return a + b'), host.token('return dangerous()')])
            self.assertEqual(target.read_bytes(), original)
            with self.assertRaises(ValueError):
                host.tool(workspace, ['TOOL', 'read_file', host.token('../secret'), '-', '-'])

    def test_completion_shape_refusal(self):
        self.assertEqual(host.completion_content({'choices': [{'message': {'content': '{}'}}]}), '{}')
        for response in ({'choices': []}, {}, [], None, {'choices': [None]},
                {'choices': [{'message': {'content': None}}]}):
            with self.assertRaisesRegex(ValueError, 'provider_response_shape_refused'):
                host.completion_content(response)

    def test_http_bounds_and_redirect_refusal(self):
        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):
                if self.path == '/redirect':
                    self.send_response(302)
                    self.send_header('Location', '/target')
                    self.end_headers()
                else:
                    self.send_response(200)
                    self.end_headers()
                    self.wfile.write(b'12345')

            def log_message(self, *args):
                pass

        server = HTTPServer(('127.0.0.1', 0), Handler)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            base = 'http://127.0.0.1:' + str(server.server_port)
            with self.assertRaises(ValueError):
                host.http(base + '/large', 4, 2)
            with self.assertRaises(ValueError):
                host.http(base + '/redirect', 100, 2)
            self.assertEqual(host.http(base + '/small', 5, 2), b'12345')
        finally:
            server.shutdown()
            server.server_close()
            worker.join(timeout=2)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--test-root', required=True, type=Path)
    args, rest = parser.parse_known_args()
    TEST_ROOT = args.test_root
    TEST_ROOT.mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[__file__, *rest])
