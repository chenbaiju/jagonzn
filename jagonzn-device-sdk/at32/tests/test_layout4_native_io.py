import unittest
from at32_flash_protection import FLASH, OPTIONS
from layout4_native_io import Layout4NativeIO


class Probe:
    def __init__(self): self.flash_loader = True; self.calls = []
    def exchange(self, commands): self.calls.append(commands); return ''
    def _load(self, address, data): self.calls.append((address, data))


class Tests(unittest.TestCase):
    def test_narrow_password_and_option_writes(self):
        probe = Probe(); io = Layout4NativeIO(probe)
        io.write32(FLASH + 0x7c, 123)
        io.write16(OPTIONS, 0xa5)
        self.assertEqual(len(probe.calls), 2)
        for address, value in ((OPTIONS, 0xcc), (OPTIONS + 2, 0xa5)):
            with self.assertRaises(ValueError): io.write16(address, value)
        for value in (0, 0xffffffff, True):
            with self.assertRaises(ValueError): io.write32(FLASH + 0x7c, value)
        with self.assertRaises(ValueError): io.write32(CTRL_ADDRESS, 1)

    def test_page_alignment_bounds_and_loader(self):
        probe = Probe(); io = Layout4NativeIO(probe)
        io.write_page(0x1fc00, b'x' * 1024)
        self.assertEqual(probe.calls[-1][0], 0x0801fc00)
        for offset, data in ((-1024, b'x' * 1024), (0x20000, b'x' * 1024),
                             (1, b'x' * 1024), (0, b'x')):
            with self.assertRaises(ValueError): io.write_page(offset, data)
        probe.flash_loader = False
        with self.assertRaises(ValueError): io.write_page(0, b'x' * 1024)


CTRL_ADDRESS = FLASH + 0x10

if __name__ == '__main__': unittest.main()
