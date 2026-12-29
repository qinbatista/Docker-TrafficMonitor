"""Create a transactionally consistent, single-file TrafficMonitor backup."""
from contextlib import closing
from pathlib import Path
import os
import sqlite3
import sys
import time


def verify(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError('Missing database')
    with closing(sqlite3.connect(path.as_uri()+'?mode=ro&immutable=1', uri=True)) as db:
        if db.execute('PRAGMA integrity_check').fetchall() != [('ok',)]:
            raise ValueError('Database integrity check failed')
        for name in ('totals','seconds','minutes'):
            db.execute('SELECT t,iface,proto,port,rx,tx FROM '+name+' LIMIT 1').fetchall()
        row, = db.execute('SELECT last,n FROM status WHERE id=1').fetchall()
        if not all(isinstance(x,int) and x>0 for x in row):
            raise ValueError('Missing sample watermark')
        return row


def capture(source, target):
    if source.is_symlink() or not source.is_file():
        raise ValueError('Expected live SQLite file')
    with target.open('xb') as output:
        os.fchmod(output.fileno(),0o600)
    try:
        with closing(sqlite3.connect(source.as_uri()+'?mode=ro', uri=True)) as db, closing(sqlite3.connect(target)) as copy:
            # An unpinned online backup can restart after every collector commit.
            # A WAL read transaction keeps one cut and still permits new samples.
            deadline = time.monotonic() + 180

            def progress(status, remaining, total):
                if time.monotonic() >= deadline:
                    raise TimeoutError('Traffic snapshot exceeded its copy budget')

            if db.execute('PRAGMA journal_mode').fetchone()[0].lower() == 'wal':
                db.execute('BEGIN')
                db.execute('SELECT count(*) FROM sqlite_schema').fetchone()
            try:
                db.backup(copy, pages=1024, sleep=0.1, progress=progress)
            finally:
                db.rollback()
            copy.execute('PRAGMA journal_mode=DELETE').fetchone()
        return verify(target)
    except BaseException:
        target.unlink(missing_ok=True)
        raise


if __name__=='__main__':
    os.umask(0o077)
    print(capture(*(Path(arg).absolute() for arg in sys.argv[1:])))
