"""Version 1 wire validation. Exceptions contain fixed codes, never payload data."""
import copy
import json
from pathlib import Path
import re
from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parent.parent
LIMITS = json.loads((ROOT/'contract/limits.json').read_text())
ENUMS = json.loads((ROOT/'contract/enums.json').read_text())
SCHEMA = json.loads((ROOT/'contract/v1.schema.json').read_text())
Draft202012Validator.check_schema(SCHEMA)
VALIDATOR = Draft202012Validator(SCHEMA)


class ContractViolation(ValueError):
    pass


def _pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ContractViolation('DUPLICATE_KEY')
        result[key] = value
    return result


def _tree(value, depth=0):
    if depth > LIMITS['max_depth']:
        raise ContractViolation('DEPTH')
    if isinstance(value, str):
        try:
            value.encode('utf-8', errors='strict')
        except UnicodeError:
            raise ContractViolation('UTF8') from None
        if any(ord(c) < 32 or ord(c) == 127 for c in value):
            raise ContractViolation('CONTROL_CHARACTER')
    elif isinstance(value, dict):
        for key, child in value.items():
            _tree(key, depth+1)
            _tree(child, depth+1)
    elif isinstance(value, list):
        for child in value:
            _tree(child, depth+1)


def _steam_id(value):
    if value is not None and (len(value) == 20 and value > '18446744073709551615'):
        raise ContractViolation('STEAM_ID')


def validate(message):
    _tree(message)
    if not VALIDATOR.is_valid(message):
        raise ContractViolation('SCHEMA')
    data = message['data']
    if message['kind'] == 'library_page':
        _steam_id(data['account_steam_id'])
        games = data['games']
        ids = [g['appid'] for g in games]
        if ids != sorted(set(ids)) or len(games) > data['total_count']:
            raise ContractViolation('PAGE')
        if data['next_cursor'] is not None and (not games or len(games) >= data['total_count']):
            raise ContractViolation('PAGE')
        for game in games:
            if len(game['name'].encode('utf-8')) > LIMITS['max_name_utf8_bytes'] or not game['name'].strip(' '):
                raise ContractViolation('NAME')
    elif message['kind'] in ['catalog_page','playtime_page']:
        _steam_id(data['account_steam_id'])
        apps=data['apps'];ids=[a['appid'] for a in apps]
        types=['game','dlc','tool','demo','other','unknown']
        if (ids!=sorted(set(ids)) or data['offset']+len(ids)>data['total_count'] or
            (data['total_count']>0 and not ids) or (data['total_count']==0 and data['offset']!=0) or
            ((data['next_cursor'] is not None)!=(data['offset']+len(ids)<data['total_count'])) or
            sum(data['counts'])!=data['total_count'] or data['missing_names']>data['total_count'] or
            any(sum(a['app_type']==t for a in apps)>data['counts'][i] for i,t in enumerate(types)) or
            sum(a['name'] is None for a in apps)>data['missing_names']):
            raise ContractViolation('PAGE')
        for app in apps:
            if app['name'] is not None and (not app['name'].strip() or len(app['name'].encode())>256):
                raise ContractViolation('NAME')
        if message['kind']=='playtime_page':
            known,zero,missing=data['playtime_counts']
            if (known+missing!=data['total_count'] or zero>known or
                ((data['playtime_status']=='ready')!=(data['playtime_synced_at'] is not None)) or
                (data['playtime_status']=='unavailable' and known!=0) or
                sum(a['playtime_minutes'] is not None for a in apps)>known or
                sum(a['playtime_minutes']==0 for a in apps)>zero or
                sum(a['playtime_minutes'] is None for a in apps)>missing):
                raise ContractViolation('PLAYTIME')
    elif message['kind'] == 'licenses_page':
        _steam_id(data['account_steam_id'])
        ids=data['appids']
        if (ids!=sorted(set(ids)) or data['offset']+len(ids)>data['total_count'] or
            (data['total_count']>0 and not ids) or (data['total_count']==0 and data['offset']!=0) or
            ((data['next_cursor'] is not None)!=(data['offset']+len(ids)<data['total_count']))):
            raise ContractViolation('PAGE')
    elif message['kind'] == 'auth':
        _steam_id(data['steam_id'])
        state = data['state']
        waiting = state == 'waiting_for_confirmation'
        attempt = state in ['waiting_for_confirmation', 'connecting', 'denied', 'cancelled', 'expired', 'failed']
        identified = state in ['authenticated', 'reconnecting']
        polling = state in ['waiting_for_confirmation', 'connecting', 'reconnecting']
        if ((data['attempt_id'] is not None) != attempt or (data['steam_id'] is not None) != identified or
            (data['challenge_uri'] is not None) != waiting or (data['expires_at'] is not None) != waiting or
            (data['poll_after_ms'] is not None) != polling):
            raise ContractViolation('AUTH_STATE')
        if waiting and (not data['challenge_uri'].startswith('https://') or
                        len(data['challenge_uri'].encode('utf-8')) > LIMITS['max_challenge_utf8_bytes']):
            raise ContractViolation('CHALLENGE')
    elif (data['retry_after_ms'] is not None) != (data['code'] in ['RATE_LIMITED', 'STEAM_UNAVAILABLE']):
        raise ContractViolation('RETRY')
    return message


def decode(payload):
    if not isinstance(payload, bytes) or not 0 < len(payload) <= LIMITS['max_body_bytes']:
        raise ContractViolation('SIZE')
    try:
        message = json.loads(payload.decode('utf-8', errors='strict'), object_pairs_hook=_pairs,
                             parse_constant=lambda _: (_ for _ in ()).throw(ContractViolation('NUMBER')))
    except (UnicodeError, json.JSONDecodeError, RecursionError):
        raise ContractViolation('JSON') from None
    return validate(message)


def encode(message):
    validate(message)
    payload = json.dumps(message, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode('utf-8')
    if len(payload) > LIMITS['max_body_bytes']:
        raise ContractViolation('SIZE')
    return payload


def envelope(kind, data, request_id, source='fixture'):
    return validate({'api_version': 1, 'request_id': request_id, 'source': source, 'kind': kind, 'data': data})


def error(code, request_id, retry_after_ms=None):
    return envelope('error', {'code': code, 'retry_after_ms': retry_after_ms}, request_id)


def fixture(name, request_id):
    # Names come only from our fixed protocol enums or the fixed library route.
    allowed = ['library'] + ['auth-'+s for s in ENUMS['auth_states']]
    if name not in allowed:
        raise ContractViolation('FIXTURE')
    value = decode((ROOT/'contract/fixtures'/(name+'.json')).read_bytes())
    value = copy.deepcopy(value)
    value['request_id'] = request_id
    return validate(value)
