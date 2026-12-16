# 3.14.10-stock compared with 3.25.0

| | 3.14.10-stock | 3.25.0 |
|---|---|---|
| musl | musl-1.2.2-r5 | musl-1.2.6-r7 |
| ish-compat | none (stock baseline) | 1.0.0 |
| unit pass / fail / not installable | 0 / 9 / 0 | 9 / 0 / 0 |
| cli pass / fail / not installable | 61 / 12 / 3 | 69 / 7 / 0 |
| py pass / fail / not installable | 23 / 13 / 4 | 34 / 6 / 0 |
| node pass / fail / not installable | 8 / 4 / 0 | 9 / 3 / 0 |
| launch sweep | 622 programs started, 9 behave differently in iSH | 530 programs started, 6 behave differently in iSH |
| launch sweep, programs in both images: differ in iSH | 8 of 472 | 6 of 472 |

## Tests with different results

| suite | test | 3.14.10-stock | 3.25.0 |
|---|---|---|---|
| unit | unit/gs66 | FAIL | PASS |
| unit | unit/ishtest | FAIL | PASS |
| unit | unit/math | FAIL | PASS |
| unit | unit/repprefix | FAIL | PASS |
| unit | unit/sse2 | FAIL | PASS |
| unit | unit/sse3 | FAIL | PASS |
| unit | unit/sse41 | FAIL | PASS |
| unit | unit/sseops | FAIL | PASS |
| unit | unit/x87ops | FAIL | PASS |
| cli | sshd + ssh localhost | PASS | FAIL |
| cli | nc listen/connect | FAIL | PASS |
| cli | dig (no server) | FAIL | PASS |
| cli | man | FAIL | PASS |
| cli | gcc varargs codegen | PASS | FAIL |
| cli | ruby | FAIL | PASS |
| cli | php | NA | PASS |
| cli | rust cargo build | FAIL | PASS |
| cli | eza | FAIL | PASS |
| cli | delta | NA | PASS |
| cli | hyperfine | FAIL | PASS |
| cli | yq (Go) | FAIL | PASS |
| cli | gh (Go) | PASS | FAIL |
| cli | apk fix musl keeps the layer | NA | PASS |
| py | threading_timed | FAIL | PASS |
| py | fd_passing | FAIL | PASS |
| py | venv_pip_pure | FAIL | PASS |
| py | httpx_async | NA | PASS |
| py | pandas_core | FAIL | PASS |
| py | scipy_core | FAIL | PASS |
| py | matplotlib_png | FAIL | PASS |
| py | click_rich_tabulate_tqdm | NA | PASS |
| py | sqlalchemy_orm | FAIL | PASS |
| py | pydantic_models | NA | PASS |
| py | misc_c_extensions | NA | PASS |
| node | node http server+fetch | FAIL | PASS |

## Failure details for 3.14.10-stock

| test | exit | output tail |
|---|---|---|
| procps uptime | 102 | ount /proc at boot you need an /etc/fstab line like:       proc   /proc   proc    defaults   In the meantime, run "mount proc /proc -t proc" |
| nc listen/connect | 0 | nc: Invalid argument |
| dig (no server) | T124 | _TIMESTAMP) failed: Invalid argument  ; <<>> DiG 9.16.39 <<>> @127.0.0.1 +time +tries example.com ; (1 server found) ;; global options: +cmd |
| ip addr | 1 | Cannot open netlink socket: Invalid argument |
| strace | 1 | strace: test_ptrace_get_syscall_info: PTRACE_SETOPTIONS: Invalid argument |
| man | 0 | Bad system call |
| ruby | 1 | .rb:83:in `require': cannot load such file -- json (LoadError)  from /usr/lib/ruby/2.7.0/rubygems/core_ext/kernel_require.rb:83:in `require' |
| go build+run | T124 |  |
| rust cargo build | 101 | formation about this error, try `rustc --explain E0080`. error: could not compile `rp`  To learn more, run the command again with --verbose. |
| eza | 0 | sh: eza: not found |
| hyperfine | 1 | ent '-N' which wasn't expected, or isn't valid in this context  USAGE:     hyperfine [OPTIONS] <command>...  For more information try --help |
| yq (Go) | 1 | Error: unknown command ".a" for "yq" Run 'yq --help' for usage. |
| threading_timed | 1 |  "/root/pytests.py", line 33, in threading_timed     assert time.clock_gettime(time.CLOCK_BOOTTIME) > 0 OSError: [Errno 22] Invalid argument |
| multiprocessing_default | T124 |  |
| multiprocessing_fork | T124 |  |
| process_pool_executor | T124 |  |
| fd_passing | 1 | r/lib/python3.9/socket.py", line 571, in recv_fds     msg, ancdata, flags, addr = sock.recvmsg(bufsize, OSError: [Errno 22] Invalid argument |
| venv_pip_pure | T124 |  |
| pip_build_c_extension | T124 |  |
| numpy_core | 1 | e._multiarray_umath import ( RuntimeError: NumPy was built with baseline optimizations:  (SSE SSE2) but your machine doesn't support: (SSE). |
| pandas_core | 1 | e._multiarray_umath import ( RuntimeError: NumPy was built with baseline optimizations:  (SSE SSE2) but your machine doesn't support: (SSE). |
| scipy_core | 1 | e._multiarray_umath import ( RuntimeError: NumPy was built with baseline optimizations:  (SSE SSE2) but your machine doesn't support: (SSE). |
| matplotlib_png | 1 | e._multiarray_umath import ( RuntimeError: NumPy was built with baseline optimizations:  (SSE SSE2) but your machine doesn't support: (SSE). |
| sqlalchemy_orm | 1 | ssion ImportError: cannot import name 'declarative_base' from 'sqlalchemy.orm' (/usr/lib/python3.9/site-packages/sqlalchemy/orm/__init__.py) |
| psutil_info | 1 | x.py", line 1638, in _parse_stat_file     ret['blkio_ticks'] = fields[39]  # aka 'delayacct_blkio_ticks' IndexError: list index out of range |
| node http server+fetch | T124 | ections are deprecated. In the future, promise rejections that are not handled will terminate the Node.js process with a non-zero exit code. |
| node https fetch | 1 | ecution.js:81:19     at [eval]-wrapper:6:22     at evalScript (internal/process/execution.js:80:60)     at internal/main/eval_string.js:27:3 |
| npm install pure-JS libs | 132 | Size) - CommonFrameConstants::kFixedFrameSizeAboveFp + outgoing_size == result. # # # #FailureMessage Object: 0xffff9724 Illegal instruction |
| express app | 139 | NE   required: { node: '>=18' }, npm WARN EBADENGINE   current: { node: 'v14.21.3', npm: '7.17.0' } npm WARN EBADENGINE } Segmentation fault |
