"""Read optional OpenStreetMap vector evidence from an offline .osm extract."""

from xml.etree import ElementTree as ET

from shapely import make_valid, union_all
from shapely.geometry import LineString, Polygon
from shapely.ops import polygonize, transform
from pyproj import Transformer


def read_osm(path, chart_crs):
    project = Transformer.from_crs(4326, chart_crs, always_xy=True).transform
    root = ET.parse(path).getroot()
    nodes = {node.attrib['id']: (float(node.attrib['lon']), float(node.attrib['lat']))
             for node in root.iterfind('node') if node.get('lon') is not None and node.get('lat') is not None}
    ways = {}
    result = {kind: [] for kind in ('buildings', 'roads', 'water', 'bridges')}
    for element in root.iterfind('way'):
        refs = [node.attrib['ref'] for node in element.iterfind('nd')]
        if len(refs) < 2 or any(ref not in nodes for ref in refs):
            continue
        attrs = {node.attrib['k']: node.attrib['v'] for node in element.iterfind('tag')}
        attrs['osm_id'] = 'way/'+element.attrib['id']
        path = transform(project, LineString([nodes[ref] for ref in refs]))
        ways[element.attrib['id']] = path
        if path.length == 0:
            continue
        if attrs.get('bridge', 'no') != 'no' and ('highway' in attrs or 'railway' in attrs):
            result['bridges'].append((path, attrs))
        elif 'highway' in attrs and attrs.get('tunnel', 'no') == 'no' and attrs['highway'] != 'construction':
            result['roads'].append((path, attrs))
        if path.is_ring and ('building' in attrs or attrs.get('natural') == 'water'):
            kind = 'buildings' if 'building' in attrs else 'water'
            if attrs.get('building') != 'no':
                result[kind].append((make_valid(Polygon(path)), attrs))
    for element in root.iterfind('relation'):
        attrs = {node.attrib['k']: node.attrib['v'] for node in element.iterfind('tag')}
        if attrs.get('type') != 'multipolygon' or (attrs.get('natural') != 'water' and 'building' not in attrs):
            continue
        members = [node for node in element.iterfind('member') if node.get('type') == 'way']
        if any(node.get('ref') not in ways for node in members):
            continue
        outer = union_all(list(polygonize(ways[node.get('ref')] for node in members if node.get('role') != 'inner')))
        inner = union_all(list(polygonize(ways[node.get('ref')] for node in members if node.get('role') == 'inner')))
        area = outer.difference(inner)
        if not area.is_empty:
            attrs['osm_id'] = 'relation/'+element.attrib['id']
            result['water' if attrs.get('natural') == 'water' else 'buildings'].append((area, attrs))
    return result
