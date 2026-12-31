# SPDX-License-Identifier: GPL-3.0-or-later
"""The two co-op programs of a package that carries their runtimes: recompia-server.exe and recompia-world.exe, built on the
player's PC by pkp_build.py, and only once the player asked for co-op (wanted()): --coop builds them beside a finished pkp.exe, as the last
step of Set up, and --prepare after the next pkp.exe is finished. pkp.exe's own stamp and check know nothing of them; a failure here
leaves its build finished, and state() tells the Co-op page what to offer.

Both are the game's own code with the co-op edits of recomp/games/pkp (EDITS, in this order). An edit changes the generated sources of
main and refuses any it does not know, so a failed edit stops the co-op build and never gives a program with only some of them. sdk,
subsdk0 and rtld are pkp.exe's own libraries.

Both programs use pkp.exe's mod hook points. A hook point is not permission to run a mod: each program's runtime decides
which mods may run. If a hook point interferes with an edit, that program is built without hook points. Each program has
its own record so a fallback or a partial rebuild never advertises the other program's points.

Work happens in <work>/coop: the lifts (pkp.exe's own is used where it is the code a program needs), and per program the edited copy,
objects and libraries. It is removed when the programs are linked. The object cache is pkp.exe's, so only the units an edit changes
are compiled again. <work>/coop.json records what each program was made from, so a change of hook points builds both programs
again, and the checksum of both: the launcher takes the game version from it only for the very program it describes
(world_version.rs).

`b` is the running pkp_build.py: its layout, runner, lifter, compiler, cache, archive and link are used as they are.
"""
import os
import shutil
import sys

# Launcher capability marker for the optional fourth seat in server.toml.
FOUR_PLAYER_OPT_IN = True

LINUX = sys.platform.startswith('linux')
# program -> what it links against in sdk/: its runtime's import library on Windows, the shared object itself on Linux (game-build/world,
# PKP_RT_DLL=ON). The runtime lies beside the program at run time
PROGRAMS = {'recompia-server': 'librecompia_server_rt.so', 'recompia-world': 'librecompia_world_rt.so'} if LINUX else {
    'recompia-server': 'recompia_server_rt.lib', 'recompia-world': 'recompia_world_rt.lib'}
EDITS = {
    'recompia-server': ['server_ability_use_201.py', 'server_strength_201.py', 'server_challenge_players_201.py',
                        'coop_map_players_300.py',
                        'server_town_name_300.py',
                        'server_town_limit_300.py',
                        'server_event_visitor_300.py', 'server_bag_owner_300.py', 'server_talk_storage_300.py', 'server_why_300.py',
                        'server_story_warp_300.py', 'server_story_camera_300.py',
                        'server_dig_find_300.py', 'server_moments_300.py', 'server_request_near_300.py',
                        'server_story_points_300.py', 'server_eevee_friends_300.py',
                        'server_resident_player_300.py', 'coop_underwater_unlock_300.py'],
    'recompia-world': [
        'visitor_break_201.py', 'visitor_mode_store_diag_201.py', 'client_pc_ui_stores_201.py',
        'client_bag_remove_stores_201.py', 'client_tunnel_stores_201.py', 'client_ability_use_201.py', 'client_talk_offer_201.py',
        'coop_map_players_300.py',
        'client_hazard_respawn_201.py', 'client_resident_destroy_201.py', 'client_fruit_tree_201.py',
        'client_tutorial_history_201.py', 'client_strength_201.py', 'client_befriender_201.py',
        'client_pc_world_reads_201.py', 'client_actor_place_201.py', 'client_world_step_201.py', 'client_creature_plan_201.py',
        'client_arrival_201.py', 'client_rain_start_201.py', 'client_gate_road_201.py', 'client_daily_find_201.py',
        'client_creature_models_300.py', 'client_event_ownership_300.py', 'client_move_learn_300.py',
        'client_host_questions_300.py', 'client_choice_marker_300.py', 'client_building_preview_300.py',
        'client_rotom_cd_300.py', 'client_pc_link_play_300.py',
        'server_town_limit_300.py', 'client_resident_cap_300.py',
        'client_talk_tag_actor_300.py', 'client_seesaw_seat_300.py', 'coop_underwater_unlock_300.py'],
}
GAME_DIR = 'games/pkp/'
RECORD = 'coop.json'
WANTED = 'coop-wanted'                  # in <game>/build: the launcher writes it when the player presses Set up co-op
HOOKS_BUILT = {'recompia-world': 'coop-mod-hooks-built.tsv', 'recompia-server': 'coop-server-mod-hooks-built.tsv'}
KEPT = (RECORD, *HOOKS_BUILT.values())   # pkp_build.py --adopt moves the records with the programs


class EditFailed(Exception):
    """An edit did not find its place in the generated sources."""


def program_file(program):
    """The program's file name in the game folder, as the launcher looks for it (world_server.rs find_world_exe)."""
    return program if LINUX else program + '.exe'


def available(b):
    """This package carries both co-op runtimes (Windows and Linux so far); without them pkp_build.py is what it always was."""
    return (os.name == 'nt' or LINUX) and not b.TARGET and all(os.path.isfile(os.path.join(b.SDK, f)) for f in PROGRAMS.values())


def stamp(b):
    """What the pair is made from besides what pkp.exe's stamp has already: this file, the edits and what they share."""
    return b.sha256(os.path.abspath(__file__)) + ' ' + b.tree_hash(
        b.RECOMP, [GAME_DIR + f for f in ['lift_edit.py'] + [f for e in EDITS.values() for f in e]])


def wanted(game):
    """The player asked for co-op, or has it from a release that built it for everyone."""
    return any(os.path.isfile(os.path.join(game, *f)) for f in
               [('build', WANTED), ('build', RECORD)] + [(program_file(p),) for p in PROGRAMS])


def parts(b, out, want, tools, compiler):
    """What the pair is made from: (each module's stamp without mod hook points, as pkp.exe's kept library has it, program -> all)."""
    lib = out.at('lib')
    plain = {name: b.module_stamp(name, nso, want, tools, compiler, '') for name, nso, _, _, _ in b.MODULES}
    kept = b.read_json(os.path.join(lib, b.MODULE_STAMPS)) or {}
    hooked = {n: kept.get(n, plain[n]) for n in plain}   # plain, or with mod hook points
    both = {'coop': stamp(b), 'sdk': tools['sdk'], 'runtime': tools['runtime']}
    points = os.path.join(lib, b.MOD_BUILT)
    hook_hash = b.sha256(points) if os.path.isfile(points) else ''
    made_of = {p: dict(both, modules=hooked, points=hook_hash) for p in PROGRAMS}
    return plain, hooked, made_of


def state(b, out):
    """The installed pair, for the Co-op page: 'missing', 'old' (made from something else than this package and pkp.exe's kept
    libraries) or 'ready'."""
    if not installed(out):
        return 'missing'
    done = b.read_json(out.at('done.json'))
    if not isinstance(done, dict) or not isinstance(done.get('tools'), dict) or not isinstance(done.get('sha256'), dict):
        return 'old'
    if done.get('mod_hooks', '') != b.modplan.read_hash(os.path.join(out.game, b.MOD_PLAN)):
        return 'old'
    options = done['tools'].get('options')
    if options and b.built_options(out, done, options):
        return 'old'
    made_of = parts(b, out, done, b.tool_stamp(), b.compiler_id())[2]
    return 'ready' if all(current(b, out, made_of, p) for p in PROGRAMS) else 'old'


def current(b, out, made_of, program):
    """The program in the game folder was made from made_of[program], and is the very file coop.json describes."""
    rec, exe = b.read_json(out.at(RECORD)), os.path.join(out.dest, program_file(program))
    if not isinstance(rec, dict) or (rec.get('made_of') or {}).get(program) != made_of[program] or not os.path.isfile(exe):
        return False
    points = out.at(HOOKS_BUILT[program])
    hashes = rec.get('hooks_built')
    if not isinstance(hashes, dict) or not os.path.isfile(points) or hashes.get(program) != b.sha256(points):
        return False
    return (rec.get('programs') or {}).get(program_file(program)) == b.sha256(exe)


def installed(out):
    return all(os.path.isfile(os.path.join(out.dest, program_file(p))) for p in PROGRAMS)


def copy_edited(b, runner, src, dst, edits):
    """A copy of main's generated sources with the edits in it. The marker is written last, so a stopped copy starts over."""
    marker = os.path.join(dst, '.edited')
    if os.path.isfile(marker):
        return
    shutil.rmtree(dst, ignore_errors=True)
    shutil.copytree(src, dst)
    for f in edits:
        rc, tail = runner.run([sys.executable, '-I', os.path.join(b.RECOMP, *GAME_DIR.split('/'), f), dst], cwd=b.RECOMP)
        if rc != 0:
            print('co-op: %s failed (exit %d):\n%s' % (f, rc, tail), flush=True)      # for setup.log
            raise EditFailed(f)
    for d, _, files in os.walk(dst):
        for n in files:
            b.flush(os.path.join(d, n))
    open(marker, 'w').write('ok\n')


def lifted_with(b, out, main):
    """pkp.exe's own lift, when this run (or a --keep) left it there and its main is the code asked for (a module_stamp())."""
    state = b.read_json(out.at('state.json'))
    lifted = state.get('modules', {}).get('main') if isinstance(state, dict) else None
    return out.at('lift') if lifted == main and os.path.isfile(out.at('lift', 'main', '.lifted')) else None


def build(b, *args):
    """Builds the programs of the pair of a build that are not there already, made from the same things (build_pair())."""
    try:
        return build_pair(b, *args)
    except EditFailed:
        raise b.Fail('Setting up co-op failed. Try again. If it fails again, attach the file setup.log from your '
                     'Recompia folder to a bug report on GitHub.')


def build_pair(b, a, out, runner, env, want, tools, compiler, cache):
    """build() for the build `out` (a Layout). Returns the files written in out.dest."""
    names = [m[0] for m in b.MODULES]
    lib = out.at('lib')
    points = os.path.join(lib, b.MOD_BUILT)             # the mod hook points in pkp.exe's libraries
    plain, hooked, made_of = parts(b, out, want, tools, compiler)
    todo = [p for p in PROGRAMS if not current(b, out, made_of, p)]
    if not todo:
        print('Co-op programs unchanged', flush=True)
        return []
    work = out.at('coop')
    if b.read_json(os.path.join(work, 'state.json')) != made_of:
        shutil.rmtree(work, ignore_errors=True)
        os.makedirs(work)
        b.write_json(os.path.join(work, 'state.json'), made_of)
    no_points = os.path.join(work, 'no-hooks.tsv')
    with open(no_points, 'w', encoding='utf-8', newline='\n') as f:
        f.write(b.modplan.built_text(None, [], b.GAME.version))

    def plain_lift(modules):
        """The folder with a lift of the modules without mod hook points."""
        there = lifted_with(b, out, plain['main']) if modules == {'main'} else None
        if not there:
            there = os.path.join(work, 'lift')
            b.lift(runner, a.exefs, there, a.jobs, {}, [n for n in names if n not in modules])
        return there

    def hooked_lift():
        """The folder with a lift of main as pkp.exe has it."""
        if hooked['main'] == plain['main']:
            return plain_lift({'main'})
        there = lifted_with(b, out, hooked['main'])
        if not there:
            there = os.path.join(work, 'lift-hooks')
            sites = b.mod_sites(b.modplan.read_plan(os.path.join(out.game, b.MOD_PLAN)), a.exefs, there)
            b.lift(runner, a.exefs, there, a.jobs, sites, [n for n in names if n != 'main'])
        return there

    def compiled(where, gen, stamps, made, record, text):
        """The libraries of the modules in stamps (module -> its module_stamp()) in work/<where>/lib, from the sources in gen."""
        obj, libs = os.path.join(work, where, 'obj'), os.path.join(work, where, 'lib')
        skip = [n for n in names if n not in stamps]
        if b.read_json(os.path.join(libs, 'stamp.json')) != made:
            b.compile_all(runner, gen(), obj, a.jobs, env, cache, skip, a.mem_per_job_mb << 20, text=text)
            b.archive(runner, obj, libs, made, env, record, stamps, skip)
        shutil.rmtree(obj, ignore_errors=True)
        return {n: os.path.join(libs, 'pkp_%s.a' % n) for n in stamps}

    def edited(program, where, lift, stamps, record, text):
        """compiled() for main with the program's edits. lift: gives the folder with the lift to edit."""
        gen = os.path.join(work, where, 'lift')

        def sources():
            copy_edited(b, runner, os.path.join(lift(), 'main'), os.path.join(gen, 'main'), EDITS[program])
            return gen
        libs = compiled(where, sources, {'main': stamps['main']}, made_of[program], record, text)
        shutil.rmtree(gen, ignore_errors=True)
        return libs

    # A role can fall back to no points. Record the actual output separately from the requested inputs in made_of.
    hashes = {p: b.sha256(out.at(HOOKS_BUILT[p])) for p in PROGRAMS if p not in todo}
    done = []
    for k, program in enumerate(todo):
        text = 'Compiling for co-op (%d of %d)' % (k + 1, len(todo))
        libs = {n: os.path.join(lib, 'pkp_%s.a' % n) for n in names}
        built = points
        try:
            libs.update(edited(program, program, hooked_lift, hooked, points, text))
        except EditFailed:
            if hooked['main'] == plain['main']:
                raise
            print("co-op: %s is made without the mods' hook points" % program, flush=True)
            built = no_points
            others = {n for n in names if n != 'main' and hooked[n] != plain[n]}
            if others:
                libs.update(compiled('shared', lambda: plain_lift(others), {n: plain[n] for n in others}, made_of[program],
                                     no_points, text))
            libs.update(edited(program, program + '-plain', lambda: plain_lift({'main'}), plain, no_points, text))
        exe = program_file(program)
        b.progress('link', k, len(todo), 'Linking %s' % exe)
        tmp = os.path.join(work, 'bin', exe)            # its own folder: on Linux the program has the name of its work folder
        os.makedirs(os.path.dirname(tmp), exist_ok=True)
        (b.link_linux if LINUX else b.link_windows)(runner, [libs[n] for n in names], PROGRAMS[program], tmp, lib, env)
        hashes[program] = b.sha256(built)
        done.append((tmp, exe, built, out.at(HOOKS_BUILT[program])))
    # all or none: the server refuses a client of another build, and the record of the points belongs to its program
    if os.path.isfile(out.at(RECORD)):
        os.remove(out.at(RECORD))
    for tmp, exe, built, record in done:
        b.flush_replace(tmp, os.path.join(out.dest, exe))
        shutil.copyfile(built, record + '.tmp')
        b.flush_replace(record + '.tmp', record)
    b.write_json(out.at(RECORD), {'modules': plain, 'made_of': made_of, 'hooks_built': hashes, 'programs': {
        program_file(p): b.sha256(os.path.join(out.dest, program_file(p))) for p in PROGRAMS}}, durable=True)
    if not a.keep:
        shutil.rmtree(work, ignore_errors=True)
    b.progress('link', len(todo), len(todo), 'Co-op programs built')
    return [exe for _, exe, _, _ in done]
