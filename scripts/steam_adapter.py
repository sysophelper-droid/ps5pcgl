"""Module boundary and deterministic fixture implementation; no Steam credentials."""
import copy
import hashlib
from typing import Protocol
from contract import ENUMS, LIMITS, fixture


class AdapterError(Exception):
    def __init__(self, code):
        if code not in ENUMS['error_http_status']:
            code = 'INTERNAL_ERROR'
        self.code = code
        super().__init__(code)


class SteamAdapter(Protocol):
    source: str
    def start_auth(self) -> dict: ...
    def poll_auth(self, attempt_id: str) -> dict: ...
    def cancel_auth(self, attempt_id: str) -> dict: ...
    def library_page(self, limit: int, cursor: str | None) -> dict: ...


class FixtureSteamAdapter:
    source = 'fixture'

    def __init__(self, games=None):
        self.library = fixture('library', '0'*32)['data']
        if games is not None:
            self.library['games'] = copy.deepcopy(games)
            self.library['total_count'] = len(games)
        self.counter = 0
        self.attempt_id = None
        self.state = 'signed_out'

    def _auth(self):
        value = fixture('auth-'+self.state, '0'*32)['data']
        if value['attempt_id'] is not None:
            value['attempt_id'] = self.attempt_id
        return value

    def start_auth(self):
        self.counter += 1
        self.attempt_id = f'{self.counter:032x}'
        self.state = 'waiting_for_confirmation'
        return self._auth()

    def _check_attempt(self, attempt_id):
        if attempt_id != self.attempt_id or self.attempt_id is None:
            raise AdapterError('STALE_ATTEMPT')

    def poll_auth(self, attempt_id):
        self._check_attempt(attempt_id)
        return self._auth()

    def cancel_auth(self, attempt_id):
        self._check_attempt(attempt_id)
        if self.state in ['waiting_for_confirmation', 'connecting']:
            self.state = 'cancelled'
        return self._auth()

    def advance_auth(self, attempt_id, state):
        """Test driver only: terminal/stale attempts cannot authenticate later."""
        self._check_attempt(attempt_id)
        allowed = {'waiting_for_confirmation': ['connecting', 'denied', 'cancelled', 'expired', 'failed'],
                   'connecting': ['authenticated', 'cancelled', 'expired', 'failed']}
        if state not in allowed.get(self.state, []):
            raise AdapterError('STALE_ATTEMPT')
        self.state = state
        return self._auth()

    def library_page(self, limit, cursor=None):
        if type(limit) is not int or not 1 <= limit <= LIMITS['max_page_games']:
            raise AdapterError('INVALID_REQUEST')
        games = self.library['games']
        if len(games) > LIMITS['max_library_games']:
            raise AdapterError('LIMIT_EXCEEDED')
        snapshot = self.library['snapshot_id']
        def token(offset):
            return hashlib.sha256(f'{snapshot}:{limit}:{offset}'.encode()).hexdigest()[:32]
        offsets = {token(i): i for i in range(limit, len(games), limit)}
        if cursor is not None and cursor not in offsets:
            raise AdapterError('INVALID_CURSOR')
        offset = offsets.get(cursor, 0)
        result = copy.deepcopy(self.library)
        result['games'] = copy.deepcopy(games[offset:offset+limit])
        result['next_cursor'] = token(offset+limit) if offset+limit < len(games) else None
        return result
