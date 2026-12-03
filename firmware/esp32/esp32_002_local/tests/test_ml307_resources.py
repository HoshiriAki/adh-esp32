#!/usr/bin/env python3
"""Source/doc UART allocation drift gate; no compiler, UART, or device needed."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]

class Resources(unittest.TestCase):
    def test_uart_source_header_contract(self):
        header = (ROOT / 'main/ml307_at.h').read_text()
        source = (ROOT / 'main/ml307_at.c').read_text()
        for macro, value in [('ML307_UART_NUMBER', 2), ('ML307_UART_RX_GPIO', 11),
                             ('ML307_UART_TX_GPIO', 12), ('ML307_UART_DEFAULT_BAUD', 115200),
                             ('ML307_UART_MIN_BAUD', 9600), ('ML307_UART_MAX_BAUD', 921600)]:
            self.assertRegex(header, rf'#define\s+{macro}\s+{value}\b')
        self.assertRegex(source, r'port\s*=\s*UART_NUM_2\s*;')
        self.assertNotRegex(source, r'port\s*=\s*UART_NUM_[01]\b')
        self.assertIn('ML307_UART_NUMBER == UART_NUM_2', source)
        for field in ['RX_GPIO', 'TX_GPIO', 'DEFAULT_BAUD', 'MIN_BAUD', 'MAX_BAUD']:
            self.assertIn('ML307_UART_' + field, source)
        for field in ['UART_DATA_8_BITS', 'UART_PARITY_DISABLE', 'UART_STOP_BITS_1']:
            self.assertIn(field, source)

    def test_docs_agree_with_driver(self):
        for name in ['CELLULAR_TRANSPORT.md', 'CONFIGURATION.md', 'HARDWARE_VALIDATION.md',
                     'DEVICE_PROTOCOL_V1.md']:
            with self.subTest(document=name):
                text = (ROOT / 'docs' / name).read_text(encoding='utf-8')
                self.assertIn('UART2', text)
                self.assertIn('UART_NUM_2', text)
                self.assertRegex(text, r'GPIO11\s+RX\s*/\s*GPIO12\s+TX')
                for word in ['UART0', 'UART1', '115200', '8N1']:
                    self.assertIn(word, text)
                self.assertNotRegex(text, r'owns UART1|占用 UART1|使用 UART1')

    def test_no_pdp_configuration_writes(self):
        # Check command literals, not comments explaining forbidden commands.
        for path in (ROOT / 'main').glob('ml307*.c'):
            source = path.read_text()
            for command in re.findall(r'"(AT\+[^"\n]*)', source):
                self.assertNotRegex(command, r'^AT\+(?:CGACT|CGATT|CGDCONT|CGDSCONT|CGAUTH|CGPIAF)=', str(path))
        source = (ROOT / 'main/ml307_at.c').read_text()
        self.assertIn('ml307_at_query_pdp(&socket_core,&snapshot)', source)
        self.assertIn('bool ready=ml307_at_status_eligible(&status)', source)

if __name__ == '__main__':
    unittest.main()
