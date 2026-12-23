#!/usr/bin/env python3

import argparse
import json
import os
import subprocess
import time


WORKER_BRANCH = 'ci/macos-worker'
ACQUISITION_ERROR = 'The job was not acquired by Runner of type hosted'


def api(path, *args, paginate=False, retry=True):
    command = ['gh', 'api', '-H', 'X-GitHub-Api-Version: 2026-03-10']
    if paginate:
        command.extend(['--paginate', '--slurp'])
    command.extend([path, *args])
    for attempt in range(6 if retry else 1):
        try:
            return json.loads(subprocess.check_output(command, text=True))
        except subprocess.CalledProcessError:
            if not retry or attempt == 5:
                raise
            time.sleep(5)


def classify(repo, run_id, workflow):
    pages = api(f'repos/{repo}/actions/runs/{run_id}/jobs?filter=all&per_page=100', paginate=True)
    jobs = {}
    for page in pages:
        for job in page['jobs']:
            name = job['name']
            if name not in jobs or job['id'] > jobs[name]['id']:
                jobs[name] = job
    if workflow == 'posix.yml':
        expected = [f'core ({config}, macos-latest)' for config in ('Debug', 'Release')]
    else:
        expected = ['macos-llvm', 'posix-llvm-mingw (macos-latest)']
        for sysroot in ('glibc-x86_64', 'glibc-arm64', 'musl-x86_64', 'musl-arm64'):
            prefix = f'macos-linux-sysroot (linux-sysroot-{sysroot},'
            matches = [name for name in jobs if name.startswith(prefix)]
            if len(matches) != 1:
                raise SystemExit(f'Missing expected job: {prefix}')
            expected.extend(matches)
    failed = False
    for name in expected:
        job = jobs.get(name)
        if job is None:
            raise SystemExit(f'Missing expected job: {name}')
        conclusion = job['conclusion']
        steps = job['steps']
        print(f'{name}: {conclusion}', flush=True)
        if conclusion == 'success' and steps and all(step['conclusion'] in ('success', 'skipped') for step in steps):
            continue
        if conclusion == 'cancelled' and not job['runner_id'] and not job['runner_name'] and not steps:
            check_id = job['check_run_url'].rsplit('/', 1)[-1]
            annotations = api(f'repos/{repo}/check-runs/{check_id}/annotations?per_page=100', paginate=True)
            if any(ACQUISITION_ERROR in annotation['message'] for page in annotations for annotation in page):
                print(f'::warning::{name}: GitHub could not provide a runner; macOS coverage unavailable', flush=True)
                continue
        failed = True
    if failed:
        raise SystemExit('A macOS workload did not succeed')


def dispatch(repo, workflow, source_sha, parallel_tests, profile_compiles):
    base = f'repos/{repo}'
    worker = api(f'{base}/git/ref/heads/{WORKER_BRANCH}')['object']['sha']
    if worker == source_sha:
        raise SystemExit('Worker must be attached to a different commit')
    path = f'{base}/contents/.github/workflows/{workflow}'
    if api(f'{path}?ref={worker}')['sha'] != api(f'{path}?ref={source_sha}')['sha']:
        raise SystemExit(f'Update {WORKER_BRANCH} with the current {workflow} before dispatching')
    args = ['-X', 'POST', '-f', f'ref={WORKER_BRANCH}', '-f', f'inputs[worker-source]={source_sha}']
    if workflow == 'posix.yml':
        args.extend(['-F', f'inputs[parallel-tests]={parallel_tests}', '-F', f'inputs[profile-compiles]={profile_compiles}'])
    response = api(f'{base}/actions/workflows/{workflow}/dispatches', *args, retry=False)
    run_id = response['workflow_run_id']
    url = f'https://github.com/{repo}/actions/runs/{run_id}'
    print(f'macOS worker: {url}', flush=True)
    if summary := os.environ.get('GITHUB_STEP_SUMMARY'):
        with open(summary, 'a', encoding='utf-8') as handle:
            handle.write(f'macOS worker: [{run_id}]({url})\n')
    for _ in range(160):
        run = api(f'{base}/actions/runs/{run_id}')
        if run['head_sha'] != worker or run['head_branch'] != WORKER_BRANCH:
            raise SystemExit('Worker ran on an unexpected commit or branch')
        if run['status'] == 'completed':
            return run_id
        time.sleep(30)
    raise SystemExit('macOS worker did not complete within 80 minutes')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('workflow', choices=('posix.yml', 'package-cache.yml'))
    parser.add_argument('--local', action='store_true')
    parser.add_argument('--parallel-tests', choices=('true', 'false'), default='false')
    parser.add_argument('--profile-compiles', choices=('true', 'false'), default='false')
    args = parser.parse_args()
    repo = os.environ['GITHUB_REPOSITORY']
    run_id = os.environ['GITHUB_RUN_ID'] if args.local else dispatch(
        repo, args.workflow, os.environ['GITHUB_SHA'], args.parallel_tests, args.profile_compiles)
    classify(repo, run_id, args.workflow)


if __name__ == '__main__':
    main()
