#!/usr/bin/env python3
"""Fine-tune a bot brain policy by self-play on local dedicated servers.

Each iteration runs --servers dedicated servers at --timescale for --seconds
of real time, every learned bot playing the current policy and recording its
decisions (bot_brain_rollout), then runs one iteration of tools/botbrain_rl.py
over what they recorded to get the next policy. The server directory must
hold a runnable hlds with the cstrike game and a cstrike/<--config> that sets
up bots (bot_quota, bot_brain 2, a map cycle that stays on the map); the loop
adds the model and rollout settings to a config of its own per server.

    python3 tools/botbrain_rl_loop.py --server build/bot-brain-spectate/srvquick \\
        --config eval.cfg --model demos.bbmodel --work ~/BotBrainData/rl/run1 --iterations 20
"""
import argparse
import heapq
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import botbrain_rl as rl  # noqa: E402

# hlds runs Counter-Strike under the Steam app id of Half-Life.
STEAM_APP_ID = '10'
# How long a stopped server gets to exit before it is killed.
STOP_SECONDS = 5.0
# A server opens its recording about a second after its start. About one start in 170 froze before it loaded a map,
# in the start-up of Steam's library ("Unexpected thread race"). A server without a recording by now starts anew.
START_SECONDS = 30.0
# Server frames per second of game time: players' servers run about 100, so
# a faster server runs more frames to keep the game's 10 ms steps. At a
# timescale of 4 an M-series core reached only half the frames asked for.
GAME_FRAMES = 100


def start_server(server, port, config, game_map, timescale, max_players, output):
    environment = dict(os.environ, SteamAppId=STEAM_APP_ID, SteamGameId=STEAM_APP_ID)
    command = ['./hlds', '-console', '-game', 'cstrike', '-port', str(port), '+sv_lan', '1', '-insecure',
               '+maxplayers', str(max_players), '-timescale', str(timescale),
               '+sys_ticrate', str(round(GAME_FRAMES * timescale)), '+servercfgfile', config, '+map', game_map]
    return subprocess.Popen(command, cwd=server, env=environment, stdin=subprocess.DEVNULL, stdout=output,
                            stderr=subprocess.STDOUT)


def stop_servers(processes, asked):
    """Ends the servers. Those in asked got their signal before: a second one could cut off their rollouts."""
    for index, process in enumerate(processes):
        if index not in asked and process.poll() is None:
            process.send_signal(signal.SIGTERM)
    deadline = time.time() + STOP_SECONDS
    for process in processes:
        try:
            process.wait(max(deadline - time.time(), 0.1))
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def count_lines(path, text):
    with open(path, 'rb') as stream:
        return sum(line.count(text) for line in stream)


def play(args, iteration, model, folder, log):
    """Runs the servers on model; returns the rollout files they wrote."""
    server = Path(args.server).resolve()
    game = server / 'cstrike'
    model_name = f'botbrain/rl-{iteration}.bbmodel'
    shutil.copyfile(model, game / model_name)
    base = (game / args.config).read_text()
    processes = []
    outputs = []
    # What comes next: (time, server, whether it is the end of its play rather than the look for its recording).
    coming = []
    asked = set()

    def start(index):
        output = open(folder / f's{index}.out', 'ab')
        outputs.append(output)
        port = args.base_port + index
        process = start_server(server, port, f'rl-{port}.cfg', args.maps[index % len(args.maps)], args.timescale,
                               args.max_players, output)
        heapq.heappush(coming, (time.monotonic() + args.seconds, index, True))
        return process

    try:
        for index in range(args.servers):
            if index > 0 and args.start_pause > 0.0:
                time.sleep(args.start_pause)
            port = args.base_port + index
            (game / f'rl-{port}.cfg').write_text(base + f'\nbot_brain_model {model_name}\n'
                                                        f'bot_brain_rollout {folder}/s{index}-\n')
            processes.append(start(index))
            if START_SECONDS < args.seconds:
                heapq.heappush(coming, (time.monotonic() + START_SECONDS, index, False))
        exited = []
        while coming:
            moment, index, ends = heapq.heappop(coming)
            time.sleep(max(moment - time.monotonic(), 0.0))
            process = processes[index]
            if not ends:
                if not any(folder.glob(f's{index}-*.bbroll')):
                    log(f'server {index} recorded nothing in {START_SECONDS:g} s; starting it again')
                    if process.poll() is None:
                        process.kill()
                    process.wait()
                    coming = [event for event in coming if event[1] != index]
                    heapq.heapify(coming)
                    processes[index] = start(index)
            elif process.poll() is not None:
                exited.append(index)
            else:
                asked.add(index)
                process.send_signal(signal.SIGTERM)
        if exited:
            log(f'servers {exited} exited early; see their .out files')
    finally:
        stop_servers(processes, asked)
        for output in outputs:
            output.close()
        (game / model_name).unlink(missing_ok=True)
    kills = sum(count_lines(folder / f's{index}.out', b' killed ') for index in range(args.servers))
    log(f'iteration {iteration}: {kills} kills on {args.servers} servers')
    return sorted(folder.glob('*.bbroll'))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--server', required=True, help='directory of a runnable hlds with cstrike')
    parser.add_argument('--config', required=True, help='server config in cstrike/ that sets up the bots')
    parser.add_argument('--model', required=True, help='the policy to start from')
    parser.add_argument('--reference', help='the policy to stay near; --model when not given')
    parser.add_argument('--work', required=True, help='directory for models, rollouts and the log')
    parser.add_argument('--iterations', type=int, default=10)
    parser.add_argument('--servers', type=int, default=16)
    parser.add_argument('--base-port', type=int, default=27100)
    parser.add_argument('--maps', nargs='+', default=['de_dust2'])
    parser.add_argument('--seconds', type=float, default=180.0, help='real seconds of play per iteration')
    parser.add_argument('--start-pause', type=float, default=0.0,
                        help='real seconds between the starts of two servers; each still plays --seconds')
    parser.add_argument('--timescale', type=float, default=2.0)
    parser.add_argument('--max-players', type=int, default=12)
    parser.add_argument('--keep-rollouts', type=int, default=2, help='iterations whose rollouts are kept on disk')
    parser.add_argument('trainer', nargs=argparse.REMAINDER,
                        help='after --, arguments for tools/botbrain_rl.py such as --policy-rate or --humans, '
                             'whose demos are those of --maps unless --human-maps is given')
    args = parser.parse_args(argv)
    # False for NaN too.
    if not (args.start_pause >= 0.0 and args.start_pause * (args.servers - 1) < args.seconds):
        parser.error('--start-pause must not be negative, and all pauses together must be shorter than --seconds')
    extra = args.trainer[1:] if args.trainer[:1] == ['--'] else args.trainer

    work = Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    journal = open(work / 'loop.log', 'a', buffering=1)

    def log(message):
        line = f'{time.strftime("%H:%M:%S")} {message}'
        print(line, flush=True)
        journal.write(line + '\n')

    reference = Path(args.reference or args.model).resolve()
    # A run picks up after its last finished iteration.
    iteration = 0
    while (work / f'policy-{iteration + 1}.bbmodel').exists():
        iteration += 1
    model = work / f'policy-{iteration}.bbmodel'
    if iteration == 0 and not model.exists():
        shutil.copyfile(args.model, model)
    log(f'starting at iteration {iteration} from {model.name}; reference {reference}')

    while iteration < args.iterations:
        folder = work / f'iter-{iteration}'
        if folder.exists():
            shutil.rmtree(folder)
        folder.mkdir()
        rollouts = play(args, iteration, model, folder, log)
        if not rollouts:
            log('no rollouts were written; stopping')
            return 1
        following = work / f'policy-{iteration + 1}.bbmodel'
        trainer_arguments = [*map(str, rollouts), '--policy', str(model), '--reference', str(reference),
                             '--state', str(work / 'state.npz'), '--output', str(following),
                             '--seed', str(iteration), *extra]
        if '--humans' in extra and '--human-maps' not in extra:
            trainer_arguments += ['--human-maps', *args.maps]
        result = subprocess.run([sys.executable, '-I', str(Path(rl.__file__)), *trainer_arguments],
                                capture_output=True, text=True)
        for line in (result.stdout + result.stderr).splitlines():
            log(f'  {line}')
        if result.returncode != 0:
            log('training failed; stopping')
            return 1
        stale = work / f'iter-{iteration - args.keep_rollouts}'
        if args.keep_rollouts > 0 and stale.exists():
            shutil.rmtree(stale)
        iteration += 1
        model = following
    log(f'done: {model}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
