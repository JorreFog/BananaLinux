#!/usr/bin/env python3
# Stand-ins for the box art servers in tests/scrape-test.sh: fake-art.py <port-file>. On 127.0.0.1 (a free port,
# written to <port-file>):
#   /libretro/<System>/Named_Boxarts/        an index naming "Yellow Planet (USA).png"; that file a red PNG
#   /libretro/<System>/Named_Titles/         an empty index
#   /gh_api/...                              GitHub's tree API for the collection (#371): the GBA's folder trees,
#                                            "Yellow Planet (USA).png" the box one; /gh_raw/... that picture
#   /gh_api_dead/                            a tree API that answers for a repository but has no trees
#   /meta/...                                404 (no genre or year from libretro)
#   /twilight/v2/art.png                     a green PNG for "Yellow Planet*", else 404 (TwilightBoxart's answers)
#   POST /twitch/token                       client_id=good-id&client_secret=good-secret: a token, else 400
#   POST /igdb/games                         with Client-ID good-id and "Bearer tok-1": Yellow Planet (a cover, a
#                                            genre, a year) for a search naming it, [] for any other; else 401
#   /img/t_cover_big_2x/yp-cover.jpg         a blue PNG (stb reads it whatever its name)
# Each request is a line in <port-file>.log: method, path, and an IGDB query's body.
import http.server, os, struct, sys, urllib.parse, zlib

def png(r, g, b, w=40, h=56):
    raw = b''.join(b'\x00' + bytes((r, g, b)) * w for _ in range(h))
    def chunk(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + \
        chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')

RED, GREEN, BLUE = png(220, 20, 20), png(20, 200, 20), png(20, 20, 220)
LOG = sys.argv[1] + '.log'

def log(line):
    with open(LOG, 'a') as f:
        f.write(line + '\n')

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body, ctype='application/octet-stream'):
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path)
        query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
        log('GET ' + path)
        if path == '/libretro/':
            return self.send(200, b'<html>index</html>', 'text/html')
        if path.startswith('/libretro/') and path.endswith('/Named_Boxarts/'):
            return self.send(200, b'<a href="Yellow%20Planet%20%28USA%29.png">x</a>\n<a href="../">up</a>', 'text/html')
        if path.startswith('/libretro/') and path.endswith('/Named_Titles/'):
            return self.send(200, b'<html></html>', 'text/html')
        if path.startswith('/libretro/') and path.endswith('/Named_Boxarts/Yellow Planet (USA).png'):
            return self.send(200, RED, 'image/png')
        # (as GitHub: the bare owner path is no API address and answers 404; a repository answers)
        if path in ('/gh_api/Nintendo_-_Nintendo_DS', '/gh_api_dead/Nintendo_-_Nintendo_DS'):
            return self.send(200, b'{}', 'application/json')
        if path == '/gh_api/Nintendo_-_Game_Boy_Advance/git/trees/master':
            return self.send(200, b'{"tree":[{"path":"Named_Boxarts","type":"tree","sha":"box-tree"},'
                                  b'{"path":"Named_Titles","type":"tree","sha":"title-tree"}]}', 'application/json')
        if path == '/gh_api/Nintendo_-_Game_Boy_Advance/git/trees/box-tree':
            return self.send(200, b'{"tree":[{"path":"Yellow Planet (USA).png","type":"blob"}]}', 'application/json')
        if path == '/gh_api/Nintendo_-_Game_Boy_Advance/git/trees/title-tree':
            return self.send(200, b'{"tree":[]}', 'application/json')
        if path == '/gh_raw/Nintendo_-_Game_Boy_Advance/master/Named_Boxarts/Yellow Planet (USA).png':
            return self.send(200, RED, 'image/png')
        if path == '/twilight/v2/art.png':
            ok = query.get('name', [''])[0].startswith('Yellow Planet') and self.headers.get('X-Twilight-Key')
            return self.send(200, GREEN, 'image/png') if ok else self.send(404, b'')
        if path == '/img/t_cover_big_2x/yp-cover.jpg':
            return self.send(200, BLUE, 'image/jpeg')
        self.send(404, b'')

    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        n = int(self.headers.get('Content-Length', '0'))
        body = self.rfile.read(n).decode()
        if path == '/twitch/token':
            q = urllib.parse.parse_qs(body)
            log('POST /twitch/token ' + q.get('client_id', [''])[0] + ' ' + q.get('grant_type', [''])[0])   # (never the secret)
            if q.get('client_id') == ['good-id'] and q.get('client_secret') == ['good-secret'] and q.get('grant_type') == ['client_credentials']:
                return self.send(200, b'{"access_token":"tok-1","expires_in":5000000,"token_type":"bearer"}', 'application/json')
            return self.send(400, b'{"status":400,"message":"invalid client secret"}', 'application/json')
        if path == '/igdb/games':
            log('POST /igdb/games ' + body)
            if self.headers.get('Client-ID') != 'good-id' or self.headers.get('Authorization') != 'Bearer tok-1':
                return self.send(401, b'{"message":"Authorization Failure"}', 'application/json')
            if 'search "Yellow Planet"' in body:
                # a near name first (IGDB's order), then the game itself
                return self.send(200, b'[{"id":1,"name":"Yellow Planet Racing","cover":{"id":9,"image_id":"wrong"}},'
                                      b'{"id":2,"name":"Yellow Planet","cover":{"id":10,"image_id":"yp-cover"},'
                                      b'"first_release_date":1104537600,"genres":[{"id":8,"name":"Platform"}]}]', 'application/json')
            return self.send(200, b'[]', 'application/json')
        self.send(404, b'')

srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
with open(sys.argv[1] + '.new', 'w') as f:
    f.write(str(srv.server_address[1]))
os.rename(sys.argv[1] + '.new', sys.argv[1])
srv.serve_forever()
