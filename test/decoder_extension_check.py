#!/usr/bin/env python3
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import automation_integration
from automation_integration import (RpcClient, free_port, new_token, port_open,
                                    write_token_file)


def main():
    binary = sys.argv[1]
    source = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    template = os.path.join(source, 'extensions', 'templates', 'decoder')
    example = os.path.join(source, 'examples', 'uart-hello.sr')

    with tempfile.TemporaryDirectory() as directory:
        data_home = os.path.join(directory, 'data')
        installed = os.path.join(data_home, 'Risetime', 'Risetime', 'extensions',
                                 'decoders', 'my_decoder')
        shutil.copytree(template, installed)
        # File paths must lie in the token's folder.
        shutil.copy(example, directory)
        example = os.path.join(directory, 'uart-hello.sr')
        automation_integration.TOKEN = new_token()
        token_file = write_token_file(directory, automation_integration.TOKEN)

        port = free_port()
        environment = dict(os.environ, QT_QPA_PLATFORM='offscreen',
                           XDG_DATA_HOME=data_home,
                           XDG_CONFIG_HOME=os.path.join(directory, 'config'))
        environment.pop('SIGROKDECODE_DIR', None)
        # Risetime's own decoders come from the source tree in a build tree.
        environment.pop('RISETIME_DECODER_DIR', None)
        log_path = os.path.join(directory, 'log')
        log = open(log_path, 'w')
        process = subprocess.Popen(
            [binary, '-c', '-D', '-d', 'demo', '--automation',
             '--automation-port', str(port), '--automation-token-file',
             token_file, '--automation-folder', directory],
            env=environment, stdout=subprocess.DEVNULL, stderr=log)
        try:
            deadline = time.time() + 30
            while not port_open(port):
                assert time.time() < deadline, 'the server did not start'
                time.sleep(0.2)

            client = RpcClient(port)
            ids = [d['id'] for d in client.call('list_decoders')['decoders']]
            assert 'qspi' in ids and 'my_decoder' in ids, ids
            # Risetime's decoders that import its helper package load, and
            # the helper, which is no decoder, is not loaded as one.
            helper_users = ['adxl345', 'can-fd', 'cjtag', 'ir_sirc', 'nrf905',
                            'sae_j1850_vpw', 'sbus_futaba', 'sle44xx',
                            'st25r39xx_spi']
            missing = [d for d in helper_users if d not in ids]
            assert not missing, missing
            with open(log_path) as handle:
                startup_log = handle.read()
            assert 'risetime_common' not in startup_log, [
                line for line in startup_log.splitlines()
                if 'risetime_common' in line]
            loaded = client.call('load_capture', path=example)
            capture = loaded['capture_id']
            channel = loaded['channels'][0] if 'channels' in loaded else '0'
            if isinstance(channel, dict):
                channel = channel['name']

            decoder = client.call('add_decoder', capture_id=capture,
                                  decoder='my_decoder',
                                  channels={'data': channel})['decoder_id']
            table = os.path.join(directory, 'table.csv')
            exported = client.call('export_decoder_table', capture_id=capture,
                                   decoder_id=decoder, path=table,
                                   columns=['sample', 'value'])
            with open(table) as handle:
                lines = handle.read().splitlines()[1:]
            values = [line.split(',')[1].strip('"') for line in lines]

            assert exported['rows'] > 0, exported
            assert set(values) == {'Rising', 'Falling'}, set(values)
            assert abs(values.count('Rising') - values.count('Falling')) <= 1, values
            # The example's UART text, inline.
            uart = client.call('add_decoder', capture_id=capture, decoder='uart',
                               channels={'rx': channel},
                               options={'baudrate': 9600})['decoder_id']
            text = client.call('get_decoder_text', capture_id=capture,
                               decoder_id=uart)
            assert text['complete'] and 'Hello' in text['text'], text
            print('uart-hello.sr text: %r' % text['text'][:60])

            # Closing Risetime asks first while a client's capture is open.
            client.call('close_capture', capture_id=capture)
            print('decoder extension: OK, %d edges on channel %s'
                  % (exported['rows'], channel))
        finally:
            process.terminate()
            process.wait(timeout=20)
            log.close()


if __name__ == '__main__':
    main()
