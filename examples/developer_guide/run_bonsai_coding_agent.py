"""Optional local-model host for adelia_coding_agent; normal CTest is offline."""
import argparse
import ast
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

BROKEN = 'def add(a, b):\n    return a - b\n'
TESTS = 'assert add(2, 3) == 5\nassert add(-2, 5) == 3\nassert add(0, 0) == 0\n'
PROMPT = '''You are a coding agent fixing a tiny Python fixture. Choose exactly one action
per turn, using the supplied task and tool observations. Reply with one JSON object only.
Tools: {"action":"read_file","path":"calculator.py"} (or test_calculator.py),
{"action":"replace_text","path":"calculator.py","old":"exact existing text","new":"replacement text"},
{"action":"run_tests"}, {"action":"finish","summary":"brief result"}.
Read the source, run the failing tests, edit the subtraction bug, run tests again, then finish.
Only calculator.py can be changed. Preserve def add(a, b); its only statement must return
a + b or a - b. No shell, imports, extra functions or other files are available.
Do not claim completion before a passing run_tests observation.'''


def sha(data):
    return hashlib.sha256(data).hexdigest()


def token(text):
    return text.encode('utf-8').hex() or '-'


def untoken(text):
    return '' if text == '-' else bytes.fromhex(text).decode('utf-8')


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise ValueError('provider_redirect_refused')


def http(url, maximum, timeout, body=None):
    request = urllib.request.Request(url, data=body,
        headers={'Content-Type': 'application/json'} if body is not None else {})
    with urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect()).open(
            request, timeout=timeout) as response:
        data = response.read(maximum + 1)
    if len(data) > maximum:
        raise ValueError('provider_response_too_large')
    return data


def valid_fixture(source):
    """This task permits one arithmetic function; generated code is not general Python."""
    tree = ast.parse(source)
    if len(tree.body) != 1 or not isinstance(tree.body[0], ast.FunctionDef):
        raise ValueError('fixture_policy_refused')
    fn = tree.body[0]
    if (fn.name != 'add' or [arg.arg for arg in fn.args.args] != ['a', 'b'] or
            fn.args.posonlyargs or fn.args.kwonlyargs or fn.args.defaults or
            fn.args.vararg or fn.args.kwarg or fn.decorator_list or fn.returns or
            any(arg.annotation for arg in fn.args.args) or len(fn.body) != 1 or
            not isinstance(fn.body[0], ast.Return)):
        raise ValueError('fixture_policy_refused')
    expression = fn.body[0].value
    if not (isinstance(expression, ast.BinOp) and isinstance(expression.op, (ast.Add, ast.Sub)) and
            isinstance(expression.left, ast.Name) and expression.left.id == 'a' and
            isinstance(expression.right, ast.Name) and expression.right.id == 'b'):
        raise ValueError('fixture_policy_refused')
    return tree


def decision(value):
    if not isinstance(value, dict):
        raise ValueError('model_object_required')
    shapes = {'read_file': {'action', 'path'},
        'replace_text': {'action', 'path', 'old', 'new'},
        'run_tests': {'action'}, 'finish': {'action', 'summary'}}
    action = value.get('action')
    if action not in shapes or set(value) != shapes[action]:
        raise ValueError('model_action_shape_refused')
    if any(not isinstance(item, str) or len(item.encode()) > 4096 for item in value.values()):
        raise ValueError('model_action_field_refused')
    return 'DECISION ' + action + ' ' + ' '.join(token(item) for item in [
        value.get('path', ''), value.get('old', ''), value.get('new', value.get('summary', ''))])


def completion_content(response):
    try:
        content = response['choices'][0]['message']['content']
    except (KeyError, IndexError, TypeError):
        raise ValueError('provider_response_shape_refused') from None
    if not isinstance(content, str):
        raise ValueError('provider_response_shape_refused')
    return content


def tool(workspace, fields):
    action, path, old, new = fields[1], *map(untoken, fields[2:])
    if action == 'read_file' and path in ('calculator.py', 'test_calculator.py') and not old and not new:
        return True, (workspace / path).read_text(encoding='utf-8')
    if action == 'replace_text' and path == 'calculator.py' and old:
        target = workspace / path
        source = target.read_text(encoding='utf-8')
        if source.count(old) != 1:
            return False, 'edit refused: old text must occur exactly once'
        changed = source.replace(old, new, 1)
        valid_fixture(changed)
        target.write_text(changed, encoding='utf-8', newline='\n')
        return True, 'edit applied; previous test verdict invalidated'
    if action == 'run_tests' and not path and not old and not new:
        tree = valid_fixture((workspace / 'calculator.py').read_text(encoding='utf-8'))
        scope = {'__builtins__': {}}
        exec(compile(tree, 'calculator.py', 'exec'), scope)
        passed = all(scope['add'](a, b) == result for a, b, result in [(2, 3, 5), (-2, 5, 3), (0, 0, 0)])
        return passed, '3/3 tests passed' if passed else 'tests failed: add(2, 3) must be 5'
    raise ValueError('host_tool_policy_refused')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--config', type=Path, default=Path('.adelia-local/model-providers.json'))
    parser.add_argument('--provider', default='bonsai2-local')
    parser.add_argument('--workspace', type=Path, required=True, help='new owned synthetic-fixture directory')
    parser.add_argument('--receipt', type=Path, required=True)
    args = parser.parse_args()
    receipt = {'disposition': 'Unavailable/Skipped', 'calls': [], 'tool_calls': 0,
        'raw_model_payloads_recorded': False, 'runtime_library_network_dependency': False}
    process = None
    try:
        if not args.config.is_file():
            receipt['reason'] = 'local_provider_config_missing'
            return 0
        config = json.loads(args.config.read_text(encoding='utf-8-sig'))
        matches = [p for p in config['providers'] if p['id'] == args.provider]
        if len(matches) != 1:
            raise ValueError('provider_binding_ambiguous')
        provider = matches[0]
        base = provider['base_url'].rstrip('/')
        address = urllib.parse.urlsplit(base)
        if (address.scheme != 'http' or address.hostname not in ('127.0.0.1', 'localhost', '::1') or
                address.username or address.password or address.query or address.fragment):
            raise ValueError('loopback_provider_required')
        timeout = min(max(provider.get('timeout_ms', 60000) / 1000, 1), 60)
        response_bound = min(provider.get('max_response_bytes', 262144), 262144)
        request_bound = min(provider.get('max_request_bytes', 16384), 16384)
        if response_bound <= 0 or request_bound <= 0 or provider.get('binding_generation', 0) <= 0:
            raise ValueError('provider_bounds_or_generation_invalid')
        model_bytes = http(base + '/v1/models', response_bound, timeout)
        models = json.loads(model_bytes)['data']
        observed = [item['id'] for item in models if item['id'] == provider.get('model')]
        if len(observed) != 1:
            raise ValueError('configured_model_not_advertised')
        model = observed[0]
        receipt.update(provider_id=provider['id'], binding_generation=provider['binding_generation'],
            model_id_sha256=sha(model.encode()), model_list_digest=sha(model_bytes))
        workspace = args.workspace.resolve()
        workspace.mkdir(parents=True, exist_ok=False)
        (workspace / 'calculator.py').write_text(BROKEN, encoding='utf-8', newline='\n')
        (workspace / 'test_calculator.py').write_text(TESTS, encoding='utf-8', newline='\n')
        process = subprocess.Popen([str(args.executable.resolve()), '--stdio'], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, encoding='utf-8')
        for _ in range(18):
            frame = process.stdout.readline(40000)
            if not frame.endswith('\n') or len(frame) >= 40000:
                raise ValueError('engine_frame_refused')
            fields = frame.strip().split(' ')
            if fields[0] == 'MODEL' and len(fields) == 2:
                context = untoken(fields[1])
                body = json.dumps({'model': model, 'temperature': 0, 'max_tokens': 512,
                    'response_format': {'type': 'json_object'}, 'messages': [
                    {'role': 'system', 'content': PROMPT}, {'role': 'user', 'content': context}]}).encode()
                if len(body) > request_bound:
                    raise ValueError('provider_request_budget_exhausted')
                started = time.monotonic()
                raw = http(base + '/v1/chat/completions', response_bound, timeout, body)
                call = {'request_sha256': sha(body), 'response_sha256': sha(raw),
                    'latency_ms': round((time.monotonic() - started) * 1000),
                    'usage': None, 'disposition': 'invalid_response'}
                receipt['calls'].append(call)
                response = json.loads(raw)
                content = completion_content(response)
                call.update(usage=response.get('usage'), disposition='response_received')
                reply = decision(json.loads(content))
            elif fields[0] == 'TOOL' and len(fields) == 5:
                for name in ('calculator.py', 'test_calculator.py'):
                    target = workspace / name
                    if target.is_symlink() or not target.is_file() or target.stat().st_nlink != 1:
                        raise ValueError('fixture_identity_refused')
                success, observation = tool(workspace, fields)
                receipt['tool_calls'] += 1
                reply = 'RESULT ' + ('1 ' if success else '0 ') + token(observation)
            elif fields[0] == 'DONE' and len(fields) == 2:
                success, _ = tool(workspace, ['TOOL', 'run_tests', '-', '-', '-'])
                if not success:
                    raise ValueError('independent_final_tests_failed')
                receipt.update(disposition='PASS', tests='3/3',
                    final_fixture_sha256=sha((workspace / 'calculator.py').read_bytes()))
                return 0
            else:
                raise ValueError('engine_stopped_or_unknown_frame')
            process.stdin.write(reply + '\n')
            process.stdin.flush()
        raise ValueError('host_frame_budget_exhausted')
    except (urllib.error.URLError, TimeoutError, ConnectionError):
        receipt.update(disposition='Unavailable/Skipped', reason='provider_unavailable_or_timeout')
        return 0
    except (ValueError, KeyError, TypeError, SyntaxError, OSError) as error:
        reason = str(error) if isinstance(error, ValueError) and re.fullmatch(r'[a-z_]+', str(error)) else type(error).__name__
        receipt.update(disposition='FAIL', reason=reason)
        return 1
    finally:
        if process is not None:
            try:
                process.stdin.close()
            except BrokenPipeError:
                pass
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=5)
            process.stdout.close()
        args.receipt.parent.mkdir(parents=True, exist_ok=True)
        args.receipt.write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
        print(json.dumps({key: value for key, value in receipt.items() if key != 'calls'}))


if __name__ == '__main__':
    sys.exit(main())
