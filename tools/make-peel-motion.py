"""Export the peeled boot sprite and its source pose sheet. Run with Pillow and NumPy."""
from pathlib import Path
import math

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ART = Path(__file__).resolve().parents[1] / "ui/assets/splash/peeled"
TILE_W, UPPER_H = 152, 76
COUNT, COLUMNS, OVERSAMPLE = 42, 7, 4
INK = (30, 15, 27)
BROWN = (143, 80, 24)
OCHRE = (203, 123, 16)
GOLD = (255, 202, 18)
SUN = (255, 221, 43)
CREAM = (255, 237, 181)


def smooth(x):
    x = min(1.0, max(0.0, x))
    return x * x * (3 - 2 * x)


# Distances along the fruit are in sprite pixels. Each skin strip shares the
# fruit's upper arc when closed and unrolls from the stem to the same halfway cup.
STATIONS = np.linspace(0.0, 1.0, 69)
CUP = np.array([77.0, 43.0])
ARC_LENGTH = 31.0
FRUIT = (255, 238, 183)
FRUIT_LIGHT = (255, 250, 217)
FRUIT_SHADOW = (225, 190, 124)
INNER = (255, 228, 146)
FIBRE = (234, 186, 101)
CONTOUR = (88, 46, 37)
GOLDEN_EDGE = (221, 147, 27)


def ease(values):
    v = np.clip(values, 0, 1)
    return v * v * (3 - 2 * v)


def outside_normal(xy):
    tangent = np.gradient(xy, axis=0)
    tangent /= np.linalg.norm(tangent, axis=1)[:, None]
    return np.column_stack((-tangent[:, 1], tangent[:, 0]))


def integrate(direction):
    increments = (direction[1:] + direction[:-1]) * (0.5 * ARC_LENGTH / (len(direction) - 1))
    return np.vstack((CUP, CUP + np.cumsum(increments, axis=0)))


def direction(angle):
    return np.column_stack((np.cos(angle), np.sin(angle)))


def area(pen, points, color):
    pen.polygon([tuple(v) for v in np.rint(np.asarray(points) * OVERSAMPLE).astype(int)], fill=color)


def band(pen, xy, n, a, b, color):
    def edge(offset):
        return xy + n * np.asarray(offset).reshape(-1, 1)
    area(pen, np.vstack((edge(a), edge(b)[::-1])), color)


def width_profile(u):
    return np.interp(u, [0,.18,.45,.70,.86,.96,1], [7.4,7.2,6.4,5.4,4.1,2.5,1.55])


def upper_angle(u):
    return np.deg2rad(-43 - 62 * u + 4 * np.sin(np.pi * u))


def skin_strip(pen, t, side):
    # The corners release first. A later section cannot advance until the bend
    # reaches it. Integrating unit tangents preserves the length of the skin.
    u = STATIONS
    if side == 'left':
        start, release, curl = .02, .46, [-107,-150,-179,-198,-226,-214]
        low, high, open_width = -1.00, -.16, 3.7
    elif side == 'right':
        start, release, curl = .18, .50, [-24,-6,20,44,48,-30]
        low, high, open_width = .30, 1.00, 3.5
    else:
        start, release, curl = .34, .53, [-37,16,62,97,116,137]
        low, high, open_width = -.25,.37,4.4
    arrive = start + .20 * (1-u)
    local = (t-arrive)/release
    turn = ease(local)
    # Brief follow-through at the loose tip after its first swing.
    settle = np.clip((local-0.7)/.67, 0, 1)
    turn = turn + .060 * u**1.5 * np.sin(2*np.pi*settle) * np.sin(np.pi*settle)
    held_angle = upper_angle(u)
    rest_angle = np.deg2rad(np.interp(u,[0,.23,.44,.67,.85,1],curl))
    if side == 'front':
        # The near strip comes towards the viewer before gravity turns its tip down.
        held = np.column_stack((direction(held_angle),np.zeros(len(u))))
        rest = np.column_stack((direction(rest_angle)*.86,np.full(len(u),.51)))
        tangent = held*(1-turn[:,None]) + rest*turn[:,None]
        tangent[:,2] += 1.08*np.sin(np.pi*turn)
        tangent /= np.linalg.norm(tangent,axis=1)[:,None]
        xy = integrate(tangent[:,:2])
    else:
        xy = integrate(direction(held_angle+(rest_angle-held_angle)*turn))
    n = outside_normal(xy)
    width = width_profile(u)
    left, right = low*width, high*width
    opening = np.clip(turn,0,1)
    # The three pieces tile the circumference of the closed fruit. A released
    # piece turns its wide inner surface towards us as it leaves the fruit.
    taper = np.interp(u,[0,.15,.50,.77,.90,1],[.80,1,1,.83,.53,.22])
    left = left*(1-opening) - open_width*taper*opening
    right = right*(1-opening) + open_width*taper*opening
    exterior = {'left':SUN, 'right':GOLDEN_EDGE, 'front':GOLD}[side]
    band(pen,xy,n,left,right,exterior)
    # Warm ridges on the outside turn to cream pith as the surface rotates.
    span = right-left
    if side == 'right':
        band(pen,xy,n,left+.04*span,left+.68*span,GOLD)
    else:
        band(pen,xy,n,left+.08*span,left+.20*span,(255,224,76))
    fraction = .83*ease((opening-.10)/.80)
    if np.any(fraction):
        first = .08 if side != 'left' else .14
        a = left+first*span
        # Only paint sections which have turned their pale face into view.
        visible = np.flatnonzero(fraction*span > .28)
        if len(visible) > 1:
            section = slice(visible[0],visible[-1]+1)
            band(pen,xy[section],n[section],a[section],(a+fraction*span)[section],INNER)
            # A narrow lip separates the curl from the still-covered lower half.
            rim = np.flatnonzero((opening>.55) & (u>.25) & (u<.93))
            if len(rim)>1:
                s = slice(rim[0],rim[-1]+1)
                band(pen,xy[s],n[s],(right-.12*span)[s],right[s],OCHRE)
            raised = np.flatnonzero((fraction*span>3.6) & (u>.18) & (u<.78))
            if len(raised)>1:
                s = slice(raised[0],raised[-1]+1)
                band(pen,xy[s],n[s],(a+.4*fraction*span)[s],(a+.54*fraction*span)[s],FIBRE)
    if side == 'left':
        # The short stalk is physically attached to one free end through every pose.
        end = xy[-1] + n[-1] * (left[-1]+right[-1])*.5
        step = xy[-1]-xy[-3]
        step /= np.linalg.norm(step)
        across = n[-1]
        bend = 1.4*math.sin(math.pi*smooth((t-.01)/.22))
        q = end + 4.4*step + bend*across
        area(pen,[end-1.4*across,end+1.45*across,q+1.5*across,q-1.2*across],OCHRE)
        area(pen,[q-step-1.4*across,q-step+1.6*across,q+step+1.3*across,q+step-1.3*across],CONTOUR)


def mark_frames():
    u = STATIONS
    fruit_xy = integrate(direction(upper_angle(u)))
    # A shorter, rounder crown sits inside the skin at rest.
    fruit_xy = CUP + .955*(fruit_xy-CUP)
    flesh_radius = width_profile(u)*np.interp(u,[0,.76,.89,.96,1],[.92,.9,.86,.73,0])
    fruit_n = outside_normal(fruit_xy)
    # The unpeeled bottom half stays anchored underneath all three strips.
    v = u[:,None]
    base = ((1-v)**3*np.array([48,48]) + 3*(1-v)**2*v*np.array([53,57])
            + 3*(1-v)*v*v*np.array([67,53]) + v**3*CUP)
    base_n = outside_normal(base)
    base_width = np.interp(u,[0,.08,.20,.45,.74,1],[.65,2.1,3.5,5.3,6.6,7.4])

    for frame in range(COUNT):
        t = frame/(COUNT-1)
        canvas = Image.new('RGBA',(TILE_W*OVERSAMPLE,UPPER_H*OVERSAMPLE))
        pen = ImageDraw.Draw(canvas)
        band(pen,fruit_xy,fruit_n,-flesh_radius,flesh_radius,FRUIT_SHADOW)
        band(pen,fruit_xy,fruit_n,-flesh_radius,.66*flesh_radius,FRUIT)
        band(pen,fruit_xy,fruit_n,-.76*flesh_radius,-.46*flesh_radius,FRUIT_LIGHT)
        s = (u>.19) & (u<.85)
        band(pen,fruit_xy[s],fruit_n[s],.25*flesh_radius[s],.34*flesh_radius[s],(245,219,161))
        skin_strip(pen,t,'right')
        skin_strip(pen,t,'left')
        skin_strip(pen,t,'front')
        band(pen,base,base_n,-base_width,base_width,OCHRE)
        band(pen,base,base_n,-base_width,.62*base_width,GOLD)
        band(pen,base,base_n,-.85*base_width,-.33*base_width,SUN)
        s = (u>.27) & (u<.76)
        band(pen,base[s],base_n[s],.19*base_width[s],.30*base_width[s],GOLDEN_EDGE)
        area(pen,[[47.8,47.3],[49.3,47.7],[50.5,49],[49.2,50.1],[47.6,48.6]],CONTOUR)
        # One continuous pixel outline keeps the closed longitudinal seams fine.
        flat = canvas.resize((TILE_W,UPPER_H),Image.Resampling.NEAREST)
        border = flat.getchannel('A').filter(ImageFilter.MaxFilter(3))
        result = Image.new('RGBA',flat.size,INK+(0,))
        result.putalpha(border)
        result.alpha_composite(flat)
        yield result


if __name__ == "__main__":
    # Keep the same crop on every pose, including the tips during follow-through.
    bounds = (39, 6, 113, 70)
    width, height = bounds[2] - bounds[0], bounds[3] - bounds[1]
    atlas = Image.new("RGBA", (COLUMNS * width, math.ceil(COUNT / COLUMNS) * height))
    for frame, pose in enumerate(mark_frames()):
        l, t, r, b = pose.getbbox()
        assert bounds[0] <= l and bounds[1] <= t and r <= bounds[2] and b <= bounds[3]
        atlas.paste(pose.crop(bounds), ((frame % COLUMNS) * width, (frame // COLUMNS) * height))
    atlas.save(ART / "peel-motion.png", optimize=True)

    # The settled three-strip pose follows BananaOS's 48-pixel-high sprite path.
    # Keep the visible artwork on rows 2–46, matching the vertical bearings of the bunch.
    opened = pose.crop(pose.getbbox())
    height = 45
    width = round(opened.width * height / opened.height)
    opened = opened.resize((width, height), Image.Resampling.NEAREST)
    sprite = Image.new("RGBA", (width + 2, 48))
    sprite.paste(opened, (1, 2))
    sprite.save(ART / "peel-open.png", optimize=True)
