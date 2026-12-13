#!/usr/bin/env python3
import argparse
import contextlib
import os
from pathlib import Path
import random
import re
import signal
import socket
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT)
PARSER = argparse.ArgumentParser()
PARSER.add_argument('--build', default='build')
PARSER.add_argument('--quick', action='store_true')
ARGS = PARSER.parse_args()
BIN = ROOT / ARGS.build
OUT = ROOT / 'resultados' / ('testes-' + Path(ARGS.build).name)
OUT.mkdir(parents=True, exist_ok=True)
SOCKET = '/tmp/scheduler.sock'
CHECKS = []
MESSAGE = struct.Struct('=iIII60i')


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def record(name):
    CHECKS.append(name)
    print('OK', name, flush=True)


class Server:
    def __init__(self, name, sched='FIFO', vm='FIFO', cores=1, frames=3, threshold=1, prefix=()):
        self.path = OUT / (name + '.log')
        self.log = self.path.open('w')
        self.process = subprocess.Popen([*prefix, str(BIN / 'ossim'), '--sched', sched,
            '--vm', vm, '--cores', str(cores), '--pframes', str(frames), '--threshold', str(threshold),
            '--vpages', '16'], stdout=self.log, stderr=subprocess.STDOUT,
            env={**os.environ, 'OSSIM_SEED': '17'})
        try:
            end = time.monotonic() + 8
            while time.monotonic() < end:
                check(self.process.poll() is None, 'Arranque falhou: ' + self.text())
                if '[READY]' in self.text():
                    return
                time.sleep(.005)
            raise AssertionError('Arranque excedeu o tempo')
        except BaseException:
            self.stop(validate=False)
            raise

    def text(self):
        return self.path.read_text(errors='replace')

    def stop(self, sig=signal.SIGTERM, validate=True):
        if self.process.poll() is None:
            self.process.send_signal(sig)
        try:
            code = self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
            raise AssertionError('Threads nao terminaram')
        finally:
            self.log.close()
        text = self.text()
        if validate:
            check(code == 0, 'Servidor terminou com erro: ' + text[-2000:])
            check('[SHUTDOWN] all threads joined' in text, 'Faltou o join das threads')
            check(not re.search(r'ERROR|WARNING|pthread:|AddressSanitizer|runtime error:', text), text[-4000:])
            check(not Path(SOCKET).exists(), 'Socket nao foi removido')
        return text


@contextlib.contextmanager
def server(name, **options):
    instance = Server(name, **options)
    try:
        yield instance
    finally:
        instance.stop()


def csv_totals(path):
    rows = [line.strip().split(',', 3) for line in Path(path).read_text().splitlines()
            if line.strip() and not line.startswith('#')]
    return sum(int(row[0]) for row in rows), sum(int(row[1]) for row in rows), sum(
        len(re.findall(r'-?\d+', row[3])) for row in rows)


def apps(instance, paths, name):
    jobs = []
    try:
        for i, path in enumerate(paths):
            logpath = OUT / f'{name}-app{i}.log'
            log = logpath.open('w')
            process = subprocess.Popen([str(BIN / 'application'), str(path)], stdout=log, stderr=subprocess.STDOUT)
            jobs.append((process, log, logpath, path))
        for process, log, logpath, path in jobs:
            code = process.wait(timeout=20)
            log.close()
            text = logpath.read_text()
            cpu, block, _ = csv_totals(path)
            check(code == 0 and ' finished at time ' in text, text)
            check(f'CPU: {cpu / 1000:.3f} seconds, BLOCKED: {block / 1000:.3f} seconds' in text,
                  'Aplicacao terminou sem cumprir todos os pedidos: ' + text)
            check(not re.search(r'invalid|No such|Broken pipe|read:', text, re.I), text)
        end = time.monotonic() + 2
        while time.monotonic() < end and instance.text().count('[CLIENT] closed') < len(paths):
            time.sleep(.005)
        text = instance.text()
        check(text.count('[CLIENT] closed') == len(paths), 'Clientes nao libertados')
        return text
    finally:
        for process, log, _, _ in jobs:
            if process.poll() is None:
                process.kill()
                process.wait()
            log.close()


def trace_invariants(text, cores, sched):
    active = {}
    peak = 0
    for line in text.splitlines():
        m = re.search(r'\[CORE (\d+)\] (START|PREEMPT|DONE) pid=(\d+)', line)
        if not m:
            continue
        core, event, pid = int(m[1]), m[2], int(m[3])
        check(0 <= core < cores, 'Core inexistente')
        if event == 'START':
            check(core not in active and pid not in active.values(), 'Processo/core executado duas vezes')
            active[core] = pid
            peak = max(peak, len(active))
        else:
            check(active.get(core) == pid, 'Fim/preempcao sem START')
            del active[core]
    check(not active, 'Faltam conclusoes de bursts')
    check(len(re.findall(r'\[THREAD\] core_worker core=\d+ tid=', text)) == cores, 'Numero de threads incorreto')
    check('[THREAD] command_worker tid=' in text and '[THREAD] block_worker tid=' in text,
          'Faltam tipos de threads')
    if sched == 'FIFO':
        check('PREEMPT' not in text, 'FIFO foi interrompido')
    return peak


def recv_message(client):
    data = b''
    while len(data) < MESSAGE.size:
        part = client.recv(MESSAGE.size - len(data))
        check(bool(part), 'Ligacao fechou antes da resposta')
        data += part
    return MESSAGE.unpack(data)


def connect():
    client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    client.settimeout(8)
    client.connect(SOCKET)
    return client


def send(client, pid, duration, pages=(), kind=0, fragmented=False):
    packet = MESSAGE.pack(pid, kind, duration, len(pages), *pages, *([0] * (60 - len(pages))))
    if fragmented:
        for offset in range(0, len(packet), 7):
            client.sendall(packet[offset:offset + 7])
            time.sleep(.001)
    else:
        client.sendall(packet)
    ack = recv_message(client)
    check(ack[0] == pid and ack[1] == 2, 'ACK incorreto')


# Modelo com frames fixas; o CLOCK anda circularmente nessas frames.
def reference(sequence, algorithm, frames, threshold):
    slots = [None] * frames
    state, backing = {}, set()
    free = list(range(frames))
    loaded, hand, accesses = [], 0, 0
    faults = ins = outs = 0
    events, victims = [], []
    for signed in sequence:
        accesses += 1
        page = abs(signed)
        if algorithm == 'NRU' and (accesses - 1) % 4 == 0:
            for entry in state.values():
                entry['r'] = 0
        hit = page in state
        events.append('HIT' if hit else 'FAULT')
        if not hit:
            faults += 1
            while len(free) < threshold:
                if algorithm == 'LRU':
                    victim = min(loaded, key=lambda p: state[p]['last'])
                elif algorithm == 'NRU':
                    victim = next((p for p in loaded if state[p]['r'] == 0), loaded[0])
                elif algorithm == 'CLOCK':
                    while slots[hand] is None or state[slots[hand]]['r']:
                        if slots[hand] is not None:
                            state[slots[hand]]['r'] = 0
                        hand = (hand + 1) % frames
                    victim = slots[hand]
                    hand = (hand + 1) % frames
                else:
                    victim = loaded[0]
                old = state.pop(victim)
                victims.append(victim)
                if old['d']:
                    outs += 1
                    backing.add(victim)
                slots[old['frame']] = None
                free.append(old['frame'])
                loaded.remove(victim)
            frame = free.pop(0)
            if page in backing:
                ins += 1
            state[page] = dict(frame=frame, r=0, d=0, last=0)
            slots[frame] = page
            loaded.append(page)
        state[page]['last'] = accesses
        state[page]['r'] = 1
        if signed < 0:
            state[page]['d'] = 1
    return (accesses, faults, ins, outs), events, victims


def memory_check(sequence, algorithm, frames, threshold, name):
    with server(name, vm=algorithm, frames=frames, threshold=threshold) as instance:
        with connect() as client:
            # Conservar as paginas entre pedidos sem depender dos tempos de lancamento.
            for page in sequence:
                send(client, 90001, 1, [page])
                check(recv_message(client)[1] == 3, 'Faltou DONE')
        end = time.monotonic() + 2
        while ' stats:' not in instance.text() and time.monotonic() < end:
            time.sleep(.005)
        text = instance.text()
        stats = re.findall(r'stats: accesses=(\d+) faults=(\d+) swap-in=(\d+) swap-out=(\d+)', text)
        check(bool(stats), 'Faltam estatisticas')
        actual = tuple(map(int, stats[-1]))
        if algorithm != 'RANDOM':
            expected, events, victims = reference(sequence, algorithm, frames, threshold)
            check(actual == expected, f'{name}: obtido {actual}, esperado {expected}')
            check(re.findall(r'vpn=\d+ (HIT|FAULT)', text) == events, 'Sequencia hit/fault incorreta')
            check(list(map(int, re.findall(r'evict algo=\w+ pid=\d+ vpn=(\d+)', text))) == victims,
                  'Escolha de vitimas incorreta')
        else:
            check(actual[0] == len(sequence) and 1 <= actual[1] <= len(sequence), 'RANDOM: contadores invalidos')
            resident = set()
            for line in text.splitlines():
                access = re.search(r'\[VM\] access=\d+ pid=\d+ vpn=(\d+) (HIT|FAULT)', line)
                evict = re.search(r'evict algo=RANDOM pid=\d+ vpn=(\d+)', line)
                if access:
                    page, event = int(access[1]), access[2]
                    check((page in resident) == (event == 'HIT'), 'RANDOM: hit/fault falso')
                if evict:
                    check(int(evict[1]) in resident, 'RANDOM: retirou uma pagina ausente')
                    resident.remove(int(evict[1]))
                ram = re.search(r'^\[RAM\]', line)
                if ram:
                    resident = set(map(int, re.findall(r'/p(\d+)\(', line)))
                    check(len(resident) <= frames, 'RANDOM: excedeu a RAM')
    record(name)


def main():
    check(not Path(SOCKET).exists(), 'Termina outro ossim antes dos testes (o socket ja existe).')
    schedulers = ['FIFO', 'RR', 'MLFQ']
    algorithms = ['FIFO', 'RANDOM', 'LRU', 'NRU', 'CLOCK']
    for cores in ([2] if ARGS.quick else [1, 2, 4]):
        for sched in schedulers:
            for vm in algorithms:
                name = f'misto-{sched}-{vm}-{cores}cores'
                paths = sorted((ROOT / 'cenarios/misto').glob('*.csv'))
                with server(name, sched=sched, vm=vm, cores=cores) as instance:
                    text = apps(instance, paths, name)
                    trace_invariants(text, cores, sched)
                    check(text.count('[VM] access=') == sum(csv_totals(p)[2] for p in paths),
                          'Acessos perdidos ou repetidos')
                    check(text.count('[BLOCK] begin') == text.count('[BLOCK] end') == 6, 'Bloqueios incorretos')
                record(name)
    seqs = [[1,2,3,1,4,1], [-1,2,1,-1,3,1], [1,2,3,4,2,5,3,2,6,1,3,4,7,3,2,1]]
    if not ARGS.quick:
        rng = random.Random(919)
        seqs.append([rng.choice([-1,1])*rng.randrange(1,9) for _ in range(55)])
    for vm in algorithms:
        for i, seq in enumerate(seqs):
            memory_check(seq, vm, 3 if i != 1 else 1, 1, f'memoria-{vm}-{i}')
        if not ARGS.quick:
            memory_check(seqs[-1], vm, 4, 3, f'threshold-{vm}')
    for sched in schedulers:
        name = f'cpu-{sched}'
        with server(name, sched=sched, vm='CLOCK', cores=2) as instance:
            text = apps(instance, sorted((ROOT / 'cenarios/cpu').glob('*.csv')), name)
            check(trace_invariants(text, 2, sched) == 2, 'Nao houve execucao simultanea')
            check(text.count('[VM] access=') == 7, 'Preempcao repetiu os acessos')
            if sched != 'FIFO':
                check(text.count('reason=QUANTUM') == 4, 'Quantum de 500ms incorreto')
            if sched == 'MLFQ':
                check('priority=2' in text, 'Faltou descida ao nivel 2')
        record(name)
    with server('fragmentado') as instance:
        with connect() as client:
            send(client, 90002, 25, [1,-2], fragmented=True)
            check(recv_message(client)[1] == 3, 'Mensagem parcial nao executada')
            send(client, 90002, 20, kind=1)
            check(recv_message(client)[1] == 3, 'BLOCK nao terminou')
    record('mensagem-fragmentada-e-block')
    with server('prioridade', sched='MLFQ') as instance:
        with connect() as long, connect() as short:
            send(long, 90010, 1600)
            end = time.monotonic() + 3
            while 'reason=QUANTUM' not in instance.text() and time.monotonic() < end:
                time.sleep(.005)
            send(short, 90011, 20)
            check(recv_message(short)[1] == 3, 'Processo prioritario nao terminou')
            check(recv_message(long)[1] == 3, 'Processo longo nao retomou')
        check('reason=PRIORITY' in instance.text(), 'MLFQ nao interrompeu para prioridade superior')
    record('mlfq-preempcao-por-prioridade')
    if not ARGS.quick:
        with server('boost', sched='MLFQ', cores=1) as instance:
            text = apps(instance, sorted((ROOT/'cenarios/boost').glob('*.csv')), 'boost')
            check('[MLFQ] BOOST' in text, 'Boost nao aconteceu')
            check('priority=2' in text, 'Processo nao desceu')
            boost = text.index('[MLFQ] BOOST')
            check(re.search(r'START pid=\d+ priority=0', text[boost:]), 'Boost nao restaurou prioridade')
        record('mlfq-boost-5000ms')
    for state, sig in [('idle', signal.SIGTERM), ('running', signal.SIGINT), ('blocked', signal.SIGTERM),
                       ('partial', signal.SIGINT)]:
        instance = Server('shutdown-' + state, cores=4)
        client = connect()
        if state == 'running':
            send(client, 90003, 5000, [-1])
        elif state == 'blocked':
            send(client, 90003, 5000, kind=1)
        elif state == 'partial':
            client.sendall(b'123')
        instance.stop(sig)
        client.close()
        record('shutdown-' + state)
    stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    stale.bind(SOCKET)
    stale.close()
    with server('socket-antigo'):
        pass
    record('recuperar-socket-antigo')
    with server('socket-ativo'):
        result = subprocess.run([str(BIN/'ossim')], capture_output=True, timeout=3)
        check(result.returncode != 0 and Path(SOCKET).exists(), 'Servidor ativo foi substituido')
    record('preservar-servidor-ativo')
    for options in [['--cores', '0'], ['--cores', '65'], ['--cores'], ['--sched', 'SJF'],
                    ['--vm', 'x'], ['--threshold', '20', '--pframes', '3'], ['--vpages', '-2']]:
        result = subprocess.run([str(BIN/'ossim'), *options], capture_output=True, timeout=3)
        check(result.returncode != 0, 'Argumentos invalidos aceites')
    record('argumentos-invalidos')
    report = f'{len(CHECKS)} testes passaram.\n' + '\n'.join(CHECKS) + '\n'
    (OUT/'resumo.txt').write_text(report)
    print(report.splitlines()[0], flush=True)


if __name__ == '__main__':
    main()
