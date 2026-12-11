import tempfile
import unittest
from pathlib import Path

from zvfuji.grain_config import format_record, parse_record, read_record, write_record


class GrainRecordTest(unittest.TestCase):
    def test_record_is_one_versioned_ascii_line(self):
        self.assertEqual(format_record(3), b'zvgrain 1 mode 3\n')

    def test_parses_its_own_record_and_windows_line_endings(self):
        self.assertEqual(parse_record(b'zvgrain 1 mode 4\n'), 4)
        self.assertEqual(parse_record(b'zvgrain 1 mode 2\r\n'), 2)

    def test_anything_unexpected_means_off(self):
        for data in (b'', b'zvgrain 2 mode 3\n', b'zvgrain 1 mode 5\n', b'zvgrain 1 mode -1\n',
                     b'zvgrain 1 mode 3 extra\n', b'ZVGRAIN 1 MODE 3\n', b'zvgrain 1 mode 3' + b' ' * 64,
                     b'\xff\xfe'):
            self.assertEqual(parse_record(data), 0, data)

    def test_out_of_range_mode_is_refused_on_write(self):
        with self.assertRaises(ValueError):
            format_record(5)

    def test_absent_file_reads_as_off(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertEqual(read_record(Path(folder) / 'missing.cfg'), 0)

    def test_write_then_read_round_trip(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'zvgrain.cfg'
            for mode in range(5):
                write_record(path, mode)
                self.assertEqual(read_record(path), mode)


if __name__ == '__main__':
    unittest.main()
