import gzip
import os
from pathlib import Path
import unittest

import test_identity


CONVERTED_BOARD = Path(os.environ.get('MST2_TEST_CONVERTED_BOARD', '/nonexistent/optional-board.txt'))
COMPONENTS = ('IPL', 'BOOT1', 'BOOT2', 'VIP1', 'VIP2', 'DIAG', 'STDB', 'STDF',
              'EMB', 'HOME')


def board_info(variant, region, **components):
    header = f'Board variant: {variant}\nBoard region: {region}\n'
    return header + ''.join(f' {label}: vers   06 , {kind} AP_date\n'
                            for label, kind in components.items())


class GenericIdentityTest(test_identity.IdentityFixture):
    @unittest.skipUnless(CONVERTED_BOARD.is_file(), 'private technical readout unavailable')
    def test_reads_captured_converted_board_with_mixed_component_types(self):
        self.fixture(train='MST2_EU_VW_P0883D    ', mu='0883')
        self.board.write_bytes(CONVERTED_BOARD.read_bytes())
        components = dict.fromkeys(COMPONENTS, 'STD2Plus_EU_VW')
        components['IPL'] = 'STD2Plus_NAR_VW'
        self.run_reader(expected=dict(test_identity.IDENTITY,
                                      firmware_train='MST2_EU_VW_P0883D',
                                      mu_version='0883', factory_variant_id='17264',
                                      factory_region='NAR', component_types=components))

    def test_reads_stock_nar_train_and_board(self):
        train = 'MST2_US_VW_P0890D'
        components = dict.fromkeys(COMPONENTS, 'STD2Plus_NAR_VW')
        self.fixture(train=train, mu='0890')
        self.board.write_text(board_info('17264', 'NAR', **components))
        self.run_reader(expected=dict(test_identity.IDENTITY, firmware_train=train,
                                      mu_version='0890', factory_variant_id='17264',
                                      factory_region='NAR', region='NAR',
                                      component_types=components))

    def test_reports_unknown_variant_mu_class_brand_and_regions(self):
        train = 'MST2_NA_SK_Z1234D'
        self.fixture(train=train, mu='9999')
        components = {'IPL': 'OtherClass_US_VW', 'VIP1': 'DifferentClass_OTHER_SK',
                      'VIP2': 'OtherClass_EU_VW'}
        self.board.write_text(board_info('9999999999', 'America', **components))
        self.run_reader(expected=dict(test_identity.IDENTITY, firmware_train=train,
                                      mu_version='9999', variant_class='DifferentClass',
                                      factory_variant_id='9999999999',
                                      factory_region='America', region='NA', brand='SK',
                                      component_types=components))

    def test_class_falls_back_to_non_ipl_component(self):
        self.fixture()
        components = {'IPL': 'OtherClass_NAR_VW', 'STDB': 'Other_Class2_EU_VW'}
        self.board.write_text(board_info('17263', 'Europe', **components))
        self.run_reader(expected=dict(test_identity.IDENTITY, variant_class='Other_Class2',
                                      component_types=components))

    def test_reads_maximum_width_tokens_for_all_components(self):
        region, brand = 'R' * 16, 'B' * 16
        variant_class = 'C' * 29
        train = f'MST2_{region}_{brand}_P0879D'
        components = dict.fromkeys(COMPONENTS, f'{variant_class}_{region}_{brand}')
        self.fixture(train=train)
        self.board.write_text(board_info('9' * 10, 'A' * 16, **components))
        self.run_reader(expected=dict(test_identity.IDENTITY, firmware_train=train,
                                      factory_variant_id='9' * 10, factory_region='A' * 16,
                                      variant_class=variant_class, region=region, brand=brand,
                                      component_types=components))

    def test_ipl_alone_does_not_identify_software_class(self):
        self.fixture()
        self.board.write_text(board_info('17263', 'Europe', IPL='STD2Plus_EU_VW'))
        self.run_reader(ok=False)

    def test_rejects_duplicate_identity_lines_even_if_identical(self):
        self.fixture()
        board = board_info('17263', 'Europe', VIP1='STD2Plus_EU_VW',
                           HOME='STD2Plus_EU_VW')
        for line in board.splitlines(keepends=True):
            with self.subTest(line=line):
                self.board.write_text(board + line)
                self.run_reader(ok=False)

    def test_rejects_malformed_board_facts_without_exposing_input(self):
        self.fixture()
        for variant, region, kind in (
            ('17264"PRIVATE-', 'NAR', 'STD2Plus_EU_VW'),
            ('17264', 'NAR"PRIVATE-', 'STD2Plus_EU_VW'),
            ('17264', 'NAR', 'STD2Plus_EU_VW"PRIVATE-'),
            ('17264', 'NAR', 'STD2Plus_EU_VW\\PRIVATE-'),
            ('17264', 'NAR', 'STD2Plus_EU_VW\x01PRIVATE-'),
            ('17264', 'NAR', 'STD2Plus_EU_VW\0PRIVATE-'),
            ('17264', 'NAR', 'STD2Plus__VW'),
            ('17264', 'NAR', 'STD2Plus_EU'),
            ('1' * 11, 'NAR', 'STD2Plus_EU_VW'),
            ('17264', 'A' * 17, 'STD2Plus_EU_VW'),
            ('17264', 'NAR', 'A' * 64 + '_EU_VW'),
        ):
            with self.subTest(variant=variant, region=region, kind=kind):
                self.board.write_text(board_info(variant, region, VIP1=kind))
                self.run_reader(ok=False)

    def test_rejects_malformed_train_facts_without_exposing_input(self):
        for train in ('MST2_EU_A"PRIVATE-_P0879D', 'MST2_EU_VW_P0A79D',
                      'MST2_EU_VW_P0879T', 'MST2_' + 'E' * 17 + '_VW_P0879D',
                      'MST2_EU_' + 'V' * 17 + '_P0879D'):
            with self.subTest(train=train):
                self.fixture(train=train)
                self.run_reader(ok=False)

    def test_rejects_oversize_board_and_database(self):
        self.fixture()
        self.board.write_bytes(test_identity.BOARD.encode() + b'X' * (1024 * 1024))
        self.run_reader(ok=False)
        self.board.write_text(test_identity.BOARD)
        self.database.write_bytes(gzip.compress(b'X' * (8 * 1024 * 1024 + 1)))
        self.run_reader(ok=False)


if __name__ == '__main__':
    unittest.main()
