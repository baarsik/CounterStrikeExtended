"""Runs the game without a visible window and drives it through files; see docs/vgui-automation.md."""
from .protocol import Result, send
from .session import PlaytestError, Session

__all__ = ['PlaytestError', 'Result', 'Session', 'send']
