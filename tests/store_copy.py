from pathlib import Path
import sys
import sqlite3
import tempfile
import unittest
from unittest import mock
from contextlib import closing

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'macos'))
from store_copy import capture, verify


class Store(unittest.TestCase):
    def test_wal_and_single_writer(self):
        with tempfile.TemporaryDirectory() as scratch:
            source, target = (Path(scratch)/f for f in ('live','copy'))
            db=sqlite3.connect(source)
            try:
                db.execute('PRAGMA journal_mode=WAL')
                db.execute('CREATE TABLE status(id,start,last,ms,n,gaps)')
                for name in ('seconds','minutes','totals'):
                    db.execute('CREATE TABLE '+name+'(t,iface,proto,port,rx,tx)')
                db.execute('INSERT INTO status VALUES (1,0,11,1,24,0)')
                db.commit()
                db.execute('UPDATE status SET n=99')
                self.assertEqual(capture(source,target),(11,24))
                db.commit()
                self.assertEqual(verify(target),(11,24))
                with self.assertRaises(FileExistsError):
                    capture(source,target)
                self.assertEqual(verify(target),(11,24))
            finally:
                db.close()

    def test_commits_between_page_batches_do_not_restart_the_copy(self):
        with tempfile.TemporaryDirectory() as scratch:
            source, target = (Path(scratch)/f for f in ('live','copy'))
            connect = sqlite3.connect
            with closing(connect(source, timeout=1)) as writer:
                writer.execute('PRAGMA journal_mode=WAL')
                writer.execute('CREATE TABLE status(id,start,last,ms,n,gaps)')
                for name in ('seconds','minutes','totals'):
                    writer.execute('CREATE TABLE '+name+'(t,iface,proto,port,rx,tx)')
                writer.execute('INSERT INTO status VALUES (1,0,11,1,24,0)')
                writer.execute('INSERT INTO totals(rx) VALUES(zeroblob(12582912))')
                writer.commit()
                steps = []

                class ConcurrentCopy(sqlite3.Connection):
                    def backup(self, dest, **kwargs):
                        original = kwargs.get('progress')

                        def progress(status, remaining, total):
                            if original:
                                original(status, remaining, total)
                            steps.append(remaining)
                            if remaining and len(steps) <= 4:
                                writer.execute('UPDATE status SET n=n+1')
                                writer.commit()

                        kwargs['progress'] = progress
                        return super().backup(dest, **kwargs)

                def opened(*args, **kwargs):
                    return connect(*args, factory=ConcurrentCopy, **kwargs)

                with mock.patch.object(sqlite3, 'connect', side_effect=opened):
                    self.assertEqual(capture(source, target), (11, 24))
                self.assertGreater(len(steps), 1)
                self.assertTrue(all(a > b for a,b in zip(steps, steps[1:])))
                self.assertGreater(writer.execute('SELECT n FROM status').fetchone()[0], 24)
                self.assertEqual(verify(target), (11, 24))


if __name__=='__main__':
    unittest.main()
