"""Functional smoke tests for Python stdlib and common packages.

Run one test: python3 pytests.py NAME   (prints OK on success)
"""
import os
import sys
import tempfile

T = {}


def test(fn):
    T[fn.__name__] = fn
    return fn


# ---------- stdlib ----------
@test
def threading_timed():
    import threading, time, queue
    e = threading.Event()
    t0 = time.monotonic()
    assert e.wait(0.2) is False and time.monotonic() - t0 >= 0.19
    q = queue.Queue()
    ts = [threading.Thread(target=lambda i=i: q.put(i * i)) for i in range(8)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    assert sorted(q.get() for _ in range(8)) == [i * i for i in range(8)]
    c = threading.Condition()
    with c:
        assert c.wait(0.1) is False
    time.sleep(0.05)
    assert time.clock_gettime(time.CLOCK_BOOTTIME) > 0


@test
def concurrent_threads():
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(4) as ex:
        assert list(ex.map(lambda x: x * 2, range(100))) == [x * 2 for x in range(100)]


def _sq(x):
    return x * x


@test
def multiprocessing_default():
    import multiprocessing as mp
    p = mp.Pool(2)
    assert p.map_async(_sq, range(10)).get(120) == [x * x for x in range(10)]
    p.close()
    p.join()


@test
def multiprocessing_spawn():
    import multiprocessing as mp
    p = mp.get_context("spawn").Pool(2)
    assert p.map_async(_sq, range(10)).get(120) == [x * x for x in range(10)]
    p.close()
    p.join()


@test
def multiprocessing_fork():
    import multiprocessing as mp
    p = mp.get_context("fork").Pool(2)
    assert p.map_async(_sq, range(10)).get(120) == [x * x for x in range(10)]
    p.close()
    p.join()


@test
def process_pool_executor():
    from concurrent.futures import ProcessPoolExecutor
    import multiprocessing as mp
    with ProcessPoolExecutor(2, mp_context=mp.get_context("spawn")) as ex:
        assert list(ex.map(_sq, range(5), timeout=120)) == [0, 1, 4, 9, 16]


@test
def subprocess_basic():
    import subprocess
    r = subprocess.run(["sh", "-c", "echo out; echo err >&2; exit 3"], capture_output=True, text=True)
    assert r.returncode == 3 and r.stdout == "out\n" and r.stderr == "err\n"
    try:
        subprocess.run(["sleep", "5"], timeout=0.5)
        raise AssertionError("no timeout")
    except subprocess.TimeoutExpired:
        pass


@test
def asyncio_stack():
    import asyncio

    async def main():
        p = await asyncio.create_subprocess_exec("echo", "hi", stdout=asyncio.subprocess.PIPE)
        out, _ = await p.communicate()
        assert out == b"hi\n"
        srv = await asyncio.start_server(lambda r, w: (w.write(b"pong"), w.close()), "127.0.0.1", 0)
        port = srv.sockets[0].getsockname()[1]
        r, w = await asyncio.open_connection("127.0.0.1", port)
        assert await r.read() == b"pong"
        srv.close()
        await asyncio.wait_for(asyncio.sleep(0.05), 1)
        try:
            await asyncio.wait_for(asyncio.sleep(5), 0.1)
            raise AssertionError
        except (asyncio.TimeoutError, TimeoutError):
            pass

    asyncio.run(main())


@test
def sockets_select():
    import socket, selectors, threading
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    s.listen()
    port = s.getsockname()[1]

    def srv():
        c, _ = s.accept()
        c.sendall(c.recv(10).upper())
        c.close()

    t = threading.Thread(target=srv)
    t.start()
    c = socket.create_connection(("127.0.0.1", port), timeout=5)
    c.sendall(b"abc")
    sel = selectors.DefaultSelector()
    sel.register(c, selectors.EVENT_READ)
    assert sel.select(5)
    assert c.recv(10) == b"ABC"
    t.join()
    a, b = socket.socketpair()
    a.sendall(b"x")
    assert b.recv(1) == b"x"


@test
def fd_passing():
    import socket, array
    a, b = socket.socketpair()
    r, w = os.pipe()
    socket.send_fds(a, [b"m"], [w])
    msg, fds, _, _ = socket.recv_fds(b, 10, 1)
    os.write(fds[0], b"ok")
    assert os.read(r, 2) == b"ok"


@test
def ssl_https():
    import ssl, urllib.request
    ctx = ssl.create_default_context()
    with urllib.request.urlopen("https://dl-cdn.alpinelinux.org/alpine/", context=ctx, timeout=20) as r:
        assert r.status == 200


@test
def compression():
    import zlib, bz2, lzma, gzip, zipfile, tarfile, io
    data = os.urandom(1000) * 50
    for m in (zlib, bz2, lzma, gzip):
        assert m.decompress(m.compress(data)) == data
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("a", data)
    assert zipfile.ZipFile(buf).read("a") == data
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "f")
        open(p, "wb").write(data)
        with tarfile.open(p + ".tar.xz", "w:xz") as t:
            t.add(p, "f")
        assert tarfile.open(p + ".tar.xz").extractfile("f").read() == data


@test
def sqlite_stdlib():
    import sqlite3
    with tempfile.TemporaryDirectory() as d:
        db = sqlite3.connect(os.path.join(d, "t.db"))
        db.execute("pragma journal_mode=wal")
        db.execute("create table t(x integer primary key, y text)")
        db.executemany("insert into t(y) values (?)", [(str(i),) for i in range(5000)])
        db.commit()
        assert db.execute("select count(*), sum(x) from t").fetchone() == (5000, 5000 * 5001 // 2)


@test
def hashing_crypto_stdlib():
    import hashlib, hmac, secrets, uuid
    assert hashlib.sha256(b"abc").hexdigest().startswith("ba7816bf")
    assert hashlib.sha3_256(b"").hexdigest().startswith("a7ffc6f8")
    assert hashlib.blake2b(b"").hexdigest().startswith("786a02f7")
    hashlib.scrypt(b"pw", salt=b"s", n=1024, r=8, p=1)
    hmac.new(b"k", b"m", "sha256").hexdigest()
    assert len(secrets.token_bytes(32)) == 32 and uuid.uuid4().version == 4


@test
def ctypes_libc():
    import ctypes, ctypes.util
    libc = ctypes.CDLL(None)
    assert libc.strlen(b"hello") == 5
    assert ctypes.util.find_library("c") is not None


@test
def decimal_fractions_math():
    import decimal, fractions, math, statistics, random
    decimal.getcontext().prec = 50
    assert str(decimal.Decimal(1) / decimal.Decimal(7))[:12] == "0.1428571428"
    assert fractions.Fraction(1, 3) + fractions.Fraction(1, 6) == fractions.Fraction(1, 2)
    assert abs(math.lgamma(10) - math.log(362880)) < 1e-9
    assert statistics.median([3, 1, 2]) == 2
    random.seed(1)
    assert random.random() == 0.13436424411240122


@test
def venv_pip_pure():
    import subprocess
    with tempfile.TemporaryDirectory() as d:
        subprocess.check_call([sys.executable, "-m", "venv", d + "/v"])
        subprocess.check_call([d + "/v/bin/pip", "install", "-q", "six", "idna"], timeout=600)
        out = subprocess.check_output([d + "/v/bin/python", "-c", "import six, idna; print(six.PY3, idna.encode('xn--bcher-kva.example'))"])
        assert b"True" in out


@test
def pip_build_c_extension():
    """Builds a C extension with gcc inside iSH and checks it computes correctly."""
    import subprocess
    with tempfile.TemporaryDirectory() as d:
        src = d + "/pkg"
        os.makedirs(src)
        open(src + "/m.c", "w").write(r'''
#include <Python.h>
#include <stdarg.h>
static long vsum(int n, ...) { va_list ap; long s = 0; va_start(ap, n); for (int i = 0; i < n; i++) s = s * 10 + va_arg(ap, long); va_end(ap); return s; }
static PyObject *f(PyObject *self, PyObject *args) { return PyLong_FromLong(vsum(5, 1L, 0L, 2L, 0L, 3L)); }
static PyMethodDef M[] = {{"f", f, METH_NOARGS, 0}, {0}};
static struct PyModuleDef D = {PyModuleDef_HEAD_INIT, "m", 0, -1, M};
PyMODINIT_FUNC PyInit_m(void) { return PyModule_Create(&D); }
''')
        open(src + "/setup.py", "w").write("from setuptools import setup, Extension\nsetup(name='m', version='1', ext_modules=[Extension('m', ['m.c'])])\n")
        subprocess.check_call([sys.executable, "-m", "venv", "--system-site-packages", d + "/v"])
        subprocess.check_call([d + "/v/bin/pip", "install", "-q", "--no-build-isolation", src], timeout=900)
        out = subprocess.check_output([d + "/v/bin/python", "-c", "import m; print(m.f())"]).strip()
        assert out == b"10203", out


@test
def curses_readline():
    import curses, readline  # noqa: F401
    import _curses  # noqa: F401


# ---------- third-party ----------
@test
def requests_https():
    import requests
    r = requests.get("https://dl-cdn.alpinelinux.org/alpine/", timeout=20)
    assert r.status_code == 200 and "latest-stable" in r.text
    s = requests.Session()
    assert s.get("https://dl-cdn.alpinelinux.org/alpine/latest-stable/", timeout=20).status_code == 200


@test
def httpx_async():
    import asyncio, httpx

    async def main():
        async with httpx.AsyncClient(timeout=20) as c:
            r = await c.get("https://dl-cdn.alpinelinux.org/alpine/")
            assert r.status_code == 200

    asyncio.run(main())


@test
def aiohttp_server_client():
    import asyncio
    from aiohttp import web, ClientSession

    async def main():
        app = web.Application()
        app.router.add_get("/", lambda req: web.json_response({"ok": 1}))
        runner = web.AppRunner(app)
        await runner.setup()
        site = web.TCPSite(runner, "127.0.0.1", 0)
        await site.start()
        port = site._server.sockets[0].getsockname()[1]
        async with ClientSession() as s:
            async with s.get(f"http://127.0.0.1:{port}/") as r:
                assert (await r.json()) == {"ok": 1}
        await runner.cleanup()

    asyncio.run(main())


@test
def numpy_core():
    import numpy as np
    rng = np.random.default_rng(0)
    a = rng.standard_normal((200, 200))
    inv = np.linalg.inv(a)
    assert np.allclose(a @ inv, np.eye(200), atol=1e-8)
    w = np.linalg.eigvalsh(a + a.T)
    assert w.shape == (200,)
    x = np.arange(1024)
    assert np.allclose(np.fft.ifft(np.fft.fft(x)).real, x)
    v = rng.integers(0, 100, 10000)
    assert np.sort(v).tolist() == sorted(v.tolist())
    assert int(np.arange(10 ** 6, dtype=np.int64).sum()) == 10 ** 6 * (10 ** 6 - 1) // 2
    assert np.float64(0.1) + np.float64(0.2) != 0.3


@test
def pandas_core():
    import pandas as pd, numpy as np, io
    df = pd.DataFrame({"k": np.arange(10000) % 7, "v": np.arange(10000, dtype=float)})
    g = df.groupby("k")["v"].sum()
    assert g.loc[0] == sum(i for i in range(10000) if i % 7 == 0)
    csv = df.to_csv(index=False)
    df2 = pd.read_csv(io.StringIO(csv))
    assert df2.shape == (10000, 2)
    ts = pd.date_range("2024-01-01", periods=48, freq="h", tz="America/Toronto")
    assert len(pd.Series(1, index=ts).resample("D").sum()) == 2
    m = df.merge(df.head(10), on="k")
    assert len(m) > 0


@test
def scipy_core():
    import numpy as np
    from scipy import optimize, integrate, linalg, sparse, stats, signal
    r = optimize.minimize(lambda x: (x[0] - 3) ** 2 + (x[1] + 1) ** 2, [0, 0])
    assert np.allclose(r.x, [3, -1], atol=1e-4)
    assert abs(integrate.quad(np.sin, 0, np.pi)[0] - 2) < 1e-9
    a = np.random.default_rng(1).standard_normal((50, 50))
    lu, piv = linalg.lu_factor(a)
    assert np.allclose(linalg.lu_solve((lu, piv), a @ np.ones(50)), np.ones(50))
    m = sparse.random(200, 200, density=0.05, random_state=0) + sparse.eye(200)
    assert sparse.linalg.spsolve(m.tocsc(), np.ones(200)).shape == (200,)
    assert abs(stats.norm.cdf(1.96) - 0.975) < 1e-3
    assert len(signal.butter(4, 0.2, output="sos")) == 2


@test
def matplotlib_png():
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    with tempfile.TemporaryDirectory() as d:
        fig, ax = plt.subplots()
        ax.plot(range(10), [x * x for x in range(10)])
        ax.set_title("t")
        fig.savefig(d + "/p.png", dpi=50)
        fig.savefig(d + "/p.svg")
        assert open(d + "/p.png", "rb").read(4) == b"\x89PNG"


@test
def pillow_formats():
    from PIL import Image, ImageFilter, ImageDraw
    import io
    im = Image.new("RGB", (300, 200), (10, 120, 200))
    ImageDraw.Draw(im).ellipse((50, 50, 150, 150), fill=(255, 0, 0))
    im = im.filter(ImageFilter.GaussianBlur(2)).resize((150, 100))
    for fmt in ("PNG", "JPEG", "WEBP", "GIF", "TIFF"):
        b = io.BytesIO()
        im.save(b, fmt)
        b.seek(0)
        assert Image.open(b).size == (150, 100), fmt


@test
def lxml_bs4():
    from lxml import etree, html
    from bs4 import BeautifulSoup
    doc = etree.fromstring(b"<r><a x='1'>t</a><a x='2'/></r>")
    assert doc.xpath("//a[@x='2']")[0].get("x") == "2"
    xslt = etree.XSLT(etree.fromstring(b'<xsl:stylesheet version="1.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform"><xsl:template match="/"><o><xsl:value-of select="count(//a)"/></o></xsl:template></xsl:stylesheet>'))
    assert str(xslt(doc)).strip().endswith("<o>2</o>")
    h = html.fromstring("<p>a<b>b</b></p>")
    assert h.text_content() == "ab"
    s = BeautifulSoup("<ul><li>1</li><li>2</li></ul>", "lxml")
    assert [li.text for li in s.find_all("li")] == ["1", "2"]
    s2 = BeautifulSoup("<p class=x>y</p>", "html.parser")
    assert s2.select_one("p.x").text == "y"


@test
def yaml_jinja_markupsafe():
    import yaml, jinja2, markupsafe
    assert yaml.load("a: [1, 2]", Loader=yaml.CSafeLoader) == {"a": [1, 2]}
    assert yaml.dump({"b": 1}, Dumper=yaml.CSafeDumper).strip() == "b: 1"
    t = jinja2.Environment(autoescape=True).from_string("{% for x in xs %}{{ x }},{% endfor %}")
    assert t.render(xs=["<a>", 2]) == "&lt;a&gt;,2,"
    assert markupsafe.escape("<") == "&lt;"


@test
def click_rich_tabulate_tqdm():
    import click, io
    from click.testing import CliRunner
    from rich.console import Console
    from rich.table import Table
    import tabulate, tqdm

    @click.command()
    @click.option("--n", default=2)
    def cli(n):
        click.echo("x" * n)

    assert CliRunner().invoke(cli, ["--n", "3"]).output == "xxx\n"
    con = Console(file=io.StringIO(), width=40)
    t = Table("a", "b")
    t.add_row("1", "2")
    con.print(t)
    assert "1" in con.file.getvalue()
    assert "a" in tabulate.tabulate([[1]], headers=["a"])
    assert sum(tqdm.tqdm(range(100), file=io.StringIO())) == 4950


@test
def flask_app():
    import flask
    app = flask.Flask("t")

    @app.route("/j/<int:n>")
    def j(n):
        return flask.jsonify(n=n * 2)

    c = app.test_client()
    assert c.get("/j/21").get_json() == {"n": 42}


@test
def django_check():
    import subprocess
    with tempfile.TemporaryDirectory() as d:
        os.makedirs(d + "/s")
        subprocess.check_call([sys.executable, "-m", "django", "startproject", "site1", d + "/s"])
        out = subprocess.run([sys.executable, d + "/s/manage.py", "check"], capture_output=True, text=True, timeout=300)
        assert out.returncode == 0, out.stderr[-300:]
        out = subprocess.run([sys.executable, d + "/s/manage.py", "migrate", "-v0"], capture_output=True, text=True, timeout=300)
        assert out.returncode == 0, out.stderr[-300:]


@test
def sqlalchemy_orm():
    from sqlalchemy import create_engine, Column, Integer, String, select
    from sqlalchemy.orm import declarative_base, Session
    B = declarative_base()

    class U(B):
        __tablename__ = "u"
        id = Column(Integer, primary_key=True)
        n = Column(String)

    e = create_engine("sqlite://")
    B.metadata.create_all(e)
    with Session(e) as s:
        s.add_all([U(n=str(i)) for i in range(100)])
        s.commit()
        assert len(s.scalars(select(U).where(U.id > 50)).all()) == 50


@test
def psutil_info():
    import psutil
    assert psutil.cpu_count() >= 1
    assert psutil.virtual_memory().total > 0
    p = psutil.Process()
    assert p.pid == os.getpid() and p.memory_info().rss > 0
    assert len(psutil.pids()) >= 1
    psutil.boot_time()
    psutil.disk_usage("/")
    psutil.cpu_percent(interval=0.1)


@test
def cryptography_lib():
    from cryptography.fernet import Fernet
    from cryptography.hazmat.primitives.asymmetric import rsa, ed25519, padding, ec
    from cryptography.hazmat.primitives import hashes
    from cryptography import x509
    f = Fernet(Fernet.generate_key())
    assert f.decrypt(f.encrypt(b"x")) == b"x"
    k = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    sig = k.sign(b"m", padding.PKCS1v15(), hashes.SHA256())
    k.public_key().verify(sig, b"m", padding.PKCS1v15(), hashes.SHA256())
    e = ed25519.Ed25519PrivateKey.generate()
    e.public_key().verify(e.sign(b"m"), b"m")
    ec.generate_private_key(ec.SECP256R1())
    assert x509 is not None


@test
def bcrypt_lib():
    import bcrypt
    h = bcrypt.hashpw(b"pw", bcrypt.gensalt(rounds=6))
    assert bcrypt.checkpw(b"pw", h)


@test
def paramiko_keys():
    import paramiko, io
    k = paramiko.Ed25519Key.from_private_key(io.StringIO(open(os.path.expanduser("~/.ssh/id_ed25519")).read())) if os.path.exists(os.path.expanduser("~/.ssh/id_ed25519")) else None
    r = paramiko.RSAKey.generate(1024)
    assert r.get_bits() >= 1024
    assert k is None or k.get_name() == "ssh-ed25519"


@test
def pydantic_models():
    from pydantic import BaseModel, ValidationError

    class M(BaseModel):
        a: int
        b: list[str] = []

    assert M(a="5").a == 5
    try:
        M(a="x")
        raise AssertionError
    except ValidationError:
        pass
    assert M.model_json_schema()["properties"]["a"]["type"] == "integer"


@test
def misc_c_extensions():
    import msgpack, zstandard, regex, dateutil.parser, pytz, attrs, datetime
    assert msgpack.unpackb(msgpack.packb({"a": [1, 2]})) == {"a": [1, 2]}
    c = zstandard.ZstdCompressor().compress(b"x" * 1000)
    assert zstandard.ZstdDecompressor().decompress(c) == b"x" * 1000
    assert regex.match(r"\p{L}+", "héllo").group() == "héllo"
    assert dateutil.parser.parse("2024-03-10T02:30:00").hour == 2
    tz = pytz.timezone("America/Toronto")
    assert tz.localize(datetime.datetime(2024, 7, 1)).utcoffset().total_seconds() == -4 * 3600

    @attrs.define
    class P:
        x: int

    assert P(1).x == 1


@test
def pytest_run():
    import subprocess
    with tempfile.TemporaryDirectory() as d:
        open(d + "/test_a.py", "w").write("import pytest\n@pytest.mark.parametrize('x',[1,2,3])\ndef test_x(x, tmp_path):\n    (tmp_path/'f').write_text('a')\n    assert x > 0\n")
        r = subprocess.run([sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", d], capture_output=True, text=True, timeout=300)
        assert r.returncode == 0 and "3 passed" in r.stdout, r.stdout[-300:]


if __name__ == "__main__":
    name = sys.argv[1]
    T[name]()
    print("OK")
