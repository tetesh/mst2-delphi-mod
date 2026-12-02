from contextlib import closing
import gzip
import json
import os
from pathlib import Path
import shlex
import sqlite3
import subprocess
import tempfile
import unittest


BASE = Path(__file__).resolve().parents[2]
SCHEMA = 'CREATE TABLE vipDB (obj_id int primary key, obj_size int, obj_data text)'
BOARD = ('Board variant: 17263\nBoard region: Europe\n'
         '  VIP1: vers   1251 , STD2Plus_EU_VW AP_date  : 0x00040000 0x00280000\n')
IDENTITY = {
    'manufacturer': 'Delphi', 'family': 'MST2',
    'firmware_train': 'MST2_EU_VW_P0879D', 'mu_version': '0879',
    'variant_class': 'STD2Plus', 'factory_variant_id': '17263',
    'factory_region': 'EU', 'region': 'EU', 'brand': 'VW',
    'component_types': {'VIP1': 'STD2Plus_EU_VW'},
}


class IdentityFixture(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = tempfile.TemporaryDirectory()
        cls.addClassCleanup(build.cleanup)
        cls.reader = Path(build.name) / 'identity-reader'
        if os.environ.get('IDENTITY_READER'):
            cls.reader = Path(os.environ['IDENTITY_READER']).resolve()
            return
        subprocess.run([
            *shlex.split(os.environ.get('CC', 'cc')), '-std=c99', '-Wall', '-Wextra',
            '-Werror', '-pedantic', str(BASE / 'installer/identity_reader.c'), '-lz',
            '-o', str(cls.reader),
        ], check=True)

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.dir = Path(work.name)
        self.database = self.dir / 'vip_sys_db.sql.gz'
        self.board = self.dir / 'board.txt'
        self.output = self.dir / 'identity.json'
        self.board.write_text(BOARD)

    def fixture(self, *, mu='0879', train='MST2_EU_VW_P0879D    ', filler=0,
                schema=SCHEMA, other_tables=0, size_delta=0, page_size=512,
                unrelated_overflow=False, duplicate_tag=None):
        sqlite = self.dir / 'fixture.sqlite'
        with closing(sqlite3.connect(sqlite)) as db, db:
            db.execute(f'PRAGMA page_size={page_size}')
            for idx in range(other_tables):
                db.execute(f'CREATE TABLE extra{idx}(data text)')
            db.execute(schema if duplicate_tag is None else schema.replace(' primary key', ''))
            for tag, value in [(100, mu), (156, train)]:
                if value is not None:
                    db.execute('INSERT INTO vipDB VALUES (?, ?, ?)',
                               (tag, len(value.encode('utf-8')) + size_delta, value))
            db.executemany('INSERT INTO vipDB VALUES (?, ?, ?)',
                           [(1000 + idx, 161, 'PRIVATE-' + 'x' * 153)
                            for idx in range(filler)])
            if unrelated_overflow:
                value = 'PRIVATE-\0' + 'x' * 4096
                db.execute('INSERT INTO vipDB VALUES (?, ?, ?)', (150, len(value), value))
            if duplicate_tag is not None:
                value = mu if duplicate_tag == 100 else train
                db.execute('INSERT INTO vipDB VALUES (?, ?, ?)', (duplicate_tag, len(value), value))
                # Restore the declared schema without rewriting the duplicate rows.
                db.execute('PRAGMA writable_schema=ON')
                db.execute("UPDATE sqlite_master SET sql=? WHERE name='vipDB'", (schema,))
            self.root = db.execute("SELECT rootpage FROM sqlite_master WHERE name='vipDB'").fetchone()[0]
        data = sqlite.read_bytes()
        sqlite.unlink()
        self.database.write_bytes(gzip.compress(data))
        return data

    def run_reader(self, *, ok=True, output=None, expected=IDENTITY):
        output = self.output if output is None else output
        result = subprocess.run([self.reader, '--database', self.database,
                                 '--board-info', self.board, '--output', output],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=5)
        self.assertNotIn(b'PRIVATE-', result.stdout + result.stderr)
        self.assertEqual(result.stdout, b'')
        if ok:
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stderr, b'')
            data = output.read_text()
            self.assertNotIn('PRIVATE-', data)
            self.assertEqual(json.loads(data), expected)
        else:
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn(result.stderr, (
                b'identity-reader: invalid or unsupported VIP database identity\n',
                b'identity-reader: invalid or unsupported board identity\n',
                b'identity-reader: cannot create identity output\n',
            ))
            if output == self.output:
                self.assertFalse(output.exists())


class IdentityTest(IdentityFixture):
    def test_padded_train_and_unrelated_board_text(self):
        self.fixture()
        self.board.write_text(BOARD + 'serial number PRIVATE-1234\n' * 21000)
        original_database = self.database.read_bytes()
        original_board = self.board.read_bytes()
        self.run_reader()
        self.assertEqual(self.output.read_bytes(),
                         b'{"manufacturer":"Delphi","family":"MST2",'
                         b'"firmware_train":"MST2_EU_VW_P0879D","mu_version":"0879",'
                         b'"variant_class":"STD2Plus","factory_variant_id":"17263",'
                         b'"factory_region":"EU","region":"EU","brand":"VW",'
                         b'"component_types":{"VIP1":"STD2Plus_EU_VW"}}\n')
        self.assertEqual(self.database.read_bytes(), original_database)
        self.assertEqual(self.board.read_bytes(), original_board)

    def test_reads_matching_train_and_mu_from_database(self):
        for train, mu in (
            ('MST2_EU_VW_P0883D', '0883'),
            ('MST2_EU_VW_P0891D', '0891'),
            ('MST2_EU_VW_P0892D', '0892'),
        ):
            with self.subTest(train=train, mu=mu):
                output = self.dir / f'identity-{mu}.json'
                self.fixture(train=train + '    ', mu=mu)
                self.run_reader(output=output,
                                expected=dict(IDENTITY, firmware_train=train, mu_version=mu))

    def test_reads_train_and_mu_independently(self):
        self.fixture(train='MST2_EU_VW_P0891D', mu='0883')
        self.run_reader(expected=dict(IDENTITY, firmware_train='MST2_EU_VW_P0891D',
                                      mu_version='0883'))

    def test_rejects_noncanonical_train_or_mu(self):
        for train, mu in (
            (' MST2_EU_VW_P0883D', '0883'),
            ('MST2_EU_VW_P0883D\t', '0883'),
            ('MST2_EU_VW_P0883D\n', '0883'),
            ('MST2_EU_VW_P0883D\0', '0883'),
            ('MST2_EU_VW_P0883D suffix', '0883'),
            ('MST2_EU_VW_P0883d', '0883'),
            ('MST2_EU_VW_P0883T', '0883'),
            ('MST2__VW_P0883D', '0883'),
            ('MST2_EU_VW_p0883D', '0883'),
            ('MST2_EU_VW_P883D', '883'),
            ('MST2_EU_VW_P00883D', '00883'),
            ('MST2_EU_VW_P08A3D', '08A3'),
            ('MST2_EU_VW_P０883D', '０883'),
            ('MST2_EU_VW_P0883D', ' 0883'),
            ('MST2_EU_VW_P0883D', '0883 '),
            ('MST2_EU_VW_P0883D', '0883\0'),
        ):
            with self.subTest(train=train, mu=mu):
                self.fixture(train=train, mu=mu)
                self.run_reader(ok=False)

    def test_nondefault_root_and_multipage_schema_and_table(self):
        raw = self.fixture(other_tables=30, filler=180)
        self.assertGreater(self.root, 2)
        self.assertEqual(raw[100], 5)
        self.assertEqual(raw[(self.root - 1) * 512], 5)
        self.run_reader()

    def test_rowid_alias_and_unpadded_train(self):
        self.fixture(schema=SCHEMA.replace('obj_id int', 'obj_id INTEGER'),
                     train='MST2_EU_VW_P0879D', page_size=4096)
        self.run_reader()

    def test_missing_train(self):
        self.fixture(train=None)
        self.run_reader(ok=False)

    def test_missing_mu(self):
        self.fixture(mu=None)
        self.run_reader(ok=False)

    def test_rejects_duplicate_database_identity_rows(self):
        for tag in (100, 156):
            with self.subTest(tag=tag):
                self.fixture(duplicate_tag=tag)
                self.run_reader(ok=False)

    def test_wrong_obj_size(self):
        self.fixture(size_delta=1)
        self.run_reader(ok=False)

    def test_missing_component(self):
        self.fixture()
        self.board.write_text('Board variant: 17263\nBoard region: Europe\n')
        self.run_reader(ok=False)

    def test_schema_column_order(self):
        self.fixture(schema='CREATE TABLE vipDB (obj_size int primary key, obj_id int, obj_data text)')
        self.run_reader(ok=False)

    def test_database_without_gzip(self):
        self.database.write_bytes(self.fixture())
        self.run_reader(ok=False)

    def test_truncated_gzip(self):
        self.fixture()
        self.database.write_bytes(self.database.read_bytes()[:-3])
        self.run_reader(ok=False)

    def test_gzip_with_trailing_bytes(self):
        self.fixture()
        self.database.write_bytes(self.database.read_bytes() + b'unexpected')
        self.run_reader(ok=False)

    def test_cyclic_table(self):
        raw = bytearray(self.fixture(filler=100))
        page = (self.root - 1) * 512
        self.assertEqual(raw[page], 5)
        raw[page + 8:page + 12] = self.root.to_bytes(4, 'big')
        self.database.write_bytes(gzip.compress(raw))
        self.run_reader(ok=False)

    def test_overflow_record(self):
        self.fixture(train='MST2_EU_VW_P0879D' + ' ' * 2000)
        self.run_reader(ok=False)

    def test_unrelated_overflow_body_is_unread(self):
        self.fixture(unrelated_overflow=True)
        self.run_reader()

    def test_output_is_input_alias(self):
        self.fixture()
        original = self.board.read_bytes()
        self.run_reader(ok=False, output=self.board)
        self.assertEqual(self.board.read_bytes(), original)

    def test_does_not_replace_an_existing_identity(self):
        self.fixture(train='MST2_EU_VW_P0891D', mu='0891')
        prior_output = self.dir / 'prior-identity.json'
        original = b'previous identity\n'
        prior_output.write_bytes(original)
        self.run_reader(ok=False, output=prior_output)
        self.assertEqual(prior_output.read_bytes(), original)


if __name__ == '__main__':
    unittest.main()
