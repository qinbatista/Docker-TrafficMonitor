from pathlib import Path
import sys
import sqlite3
import tempfile
import unittest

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

if __name__=='__main__':
    unittest.main()
