"""Read-only synthetic routes for task 08; no private Steam API is exposed."""
import re
import urllib.parse
from contract import ContractViolation, ENUMS, encode, envelope, error, fixture
from steam_adapter import AdapterError


def route(path, adapter):
    request_id = '0'*32
    try:
        if len(path.encode('utf-8')) > 1024:
            raise AdapterError('LIMIT_EXCEEDED')
        url = urllib.parse.urlsplit(path)
        query = urllib.parse.parse_qs(url.query, keep_blank_values=True, strict_parsing=True, max_num_fields=8)
        if any(len(values) != 1 for values in query.values()):
            raise AdapterError('INVALID_REQUEST')
        candidate = query.get('request_id', [''])[0]
        if not re.fullmatch('[0-9a-f]{32}', candidate):
            raise AdapterError('INVALID_REQUEST')
        request_id = candidate
        if adapter.source != 'fixture':
            raise AdapterError('PAIRING_REQUIRED')
        if url.path.startswith('/v') and not url.path.startswith('/v1/'):
            raise AdapterError('UNSUPPORTED_VERSION')
        if url.path == '/v1/fixtures/library':
            if set(query) - {'request_id', 'limit', 'cursor'}:
                raise AdapterError('INVALID_REQUEST')
            limit = query.get('limit', ['32'])[0]
            cursor = query.get('cursor', [None])[0]
            if not re.fullmatch('[1-9][0-9]?', limit) or (cursor is not None and not re.fullmatch('[0-9a-f]{32}', cursor)):
                raise AdapterError('INVALID_REQUEST')
            message = envelope('library_page', adapter.library_page(int(limit), cursor), request_id, adapter.source)
        elif url.path == '/v1/fixtures/auth':
            if set(query) != {'request_id', 'state'} or query['state'][0] not in ENUMS['auth_states']:
                raise AdapterError('INVALID_REQUEST')
            message = fixture('auth-'+query['state'][0], request_id)
        else:
            raise AdapterError('INVALID_REQUEST')
        return 200, encode(message)
    except AdapterError as exc:
        retry = 1000 if exc.code in ['RATE_LIMITED', 'STEAM_UNAVAILABLE'] else None
        return ENUMS['error_http_status'][exc.code], encode(error(exc.code, request_id, retry))
    except ContractViolation:
        return 500, encode(error('INTERNAL_ERROR', request_id))
    except ValueError:
        return 400, encode(error('INVALID_REQUEST', request_id))
    except Exception:
        return 500, encode(error('INTERNAL_ERROR', request_id))
