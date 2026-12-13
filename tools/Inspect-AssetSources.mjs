import fs from 'node:fs';
import path from 'node:path';
import { inflateSync } from 'node:zlib';

const modelFields = new Map([
    ['MODS', 'MODL'], ['MO2S', 'MOD2'], ['MO3S', 'MOD3'],
    ['MO4S', 'MOD4'], ['MO5S', 'MOD5'],
]);

function requireFormat(condition, message) {
    if (!condition) throw new Error(message);
}

function tag(bytes, offset) {
    return bytes.toString('ascii', offset, offset + 4);
}

function name(bytes) {
    const data = bytes.subarray(0, bytes.indexOf(0) < 0 ? bytes.length : bytes.indexOf(0));
    try {
        return new TextDecoder('utf-8', { fatal: true }).decode(data);
    } catch {
        return new TextDecoder('windows-1252').decode(data);
    }
}

function assetPath(value, directory) {
    const relative = value.replaceAll('\\', '/').replace(/^data\//i, '');
    requireFormat(relative && relative.split('/').every(part => part && part !== '.' &&
        part !== '..' && !/[:*?"<>|\x00-\x1f]/.test(part)), 'Invalid Data-relative asset path: ' + value);
    return directory && !relative.toLowerCase().startsWith(directory + '/') ?
        directory + '/' + relative : relative;
}

function* records(bytes, start, end, depth = 0) {
    requireFormat(depth <= 32, 'Excessive GRUP nesting');
    for (let offset = start; offset < end;) {
        requireFormat(end - offset >= 24, 'Truncated record header');
        const type = tag(bytes, offset);
        const size = bytes.readUInt32LE(offset + 4);
        const body = offset + 24;
        if (type === 'GRUP') {
            requireFormat(size >= 24 && size <= end - offset, 'Invalid GRUP size');
            yield* records(bytes, body, offset + size, depth + 1);
            offset += size;
            continue;
        }
        requireFormat(size <= end - body, 'Invalid record size');
        yield { type, flags: bytes.readUInt32LE(offset + 8), id: bytes.readUInt32LE(offset + 12),
            data: bytes.subarray(body, body + size) };
        offset = body + size;
    }
}

function* fields(record) {
    let bytes = record.data;
    if (record.flags & 0x40000) {
        const size = bytes.readUInt32LE(0);
        requireFormat(size > 0 && size <= 64 * 1024 * 1024, 'Invalid compressed record size');
        bytes = inflateSync(bytes.subarray(4), { maxOutputLength: size });
        requireFormat(bytes.length === size, 'Compressed record size mismatch');
    }
    for (let offset = 0; offset < bytes.length;) {
        requireFormat(bytes.length - offset >= 6, 'Truncated subrecord header');
        let type = tag(bytes, offset);
        let size = bytes.readUInt16LE(offset + 4);
        offset += 6;
        if (type === 'XXXX') {
            requireFormat(size === 4 && bytes.length - offset >= 10, 'Invalid XXXX field');
            size = bytes.readUInt32LE(offset);
            type = tag(bytes, offset + 4);
            offset += 10;
        }
        requireFormat(size <= bytes.length - offset, 'Invalid subrecord size');
        yield [type, bytes.subarray(offset, offset + size)];
        offset += size;
    }
}

function* alternateTextures(bytes) {
    const count = bytes.readUInt32LE(0);
    let offset = 4;
    for (let index = 0; index < count; ++index) {
        const length = bytes.readUInt32LE(offset);
        offset += 4;
        requireFormat(length <= bytes.length - offset - 8, 'Invalid alternate texture entry');
        const shape = name(bytes.subarray(offset, offset + length));
        offset += length;
        yield { shape, textureSet: bytes.readUInt32LE(offset), index: bytes.readInt32LE(offset + 4) };
        offset += 8;
    }
    requireFormat(offset === bytes.length, 'Unexpected alternate texture data');
}

function collectPlugin(file, selectedModels, matched, textureSets) {
    const bytes = fs.readFileSync(file);
    const entries = records(bytes, 0, bytes.length);
    const header = entries.next().value;
    requireFormat(header?.type === 'TES4', 'TES4 header expected in ' + file);
    const owners = [...fields(header)].filter(([type]) => type === 'MAST').map(([, data]) => name(data));
    owners.push(path.basename(file));
    function formKey(id) {
        const owner = owners[id >>> 24];
        requireFormat(owner, 'FormID has an invalid file index in ' + file);
        return owner.toLowerCase() + ':' + (id & 0xffffff).toString(16).padStart(6, '0');
    }
    // Mesh-bearing object records. Unsupported model families are left outside the report.
    const modelRecords = new Set(['ACTI', 'ADDN', 'ALCH', 'AMMO', 'ARMA', 'ARMO', 'BOOK',
        'CONT', 'DOOR', 'FLOR', 'FURN', 'HDPT', 'INGR', 'KEYM', 'LIGH', 'MISC', 'MSTT',
        'NPC_', 'PROJ', 'SCRL', 'SLGM', 'STAT', 'TACT', 'TREE', 'WEAP']);
    for (const record of entries) {
        if (record.type === 'TXST') {
            const key = formKey(record.id);
            textureSets.delete(key);
            if (!(record.flags & 0x20)) {
                const subrecords = new Map(fields(record));
                const textures = Object.fromEntries([...subrecords]
                    .filter(([type, data]) => /^TX0[0-7]$/.test(type) && name(data))
                    .map(([type, data]) => [type, assetPath(name(data), 'textures')]));
                textureSets.set(key, { source: file, editorId: name(subrecords.get('EDID') ?? Buffer.alloc(0)), textures });
            }
            continue;
        }
        if (!modelRecords.has(record.type)) continue;
        const key = formKey(record.id);
        matched.delete(key);
        if (record.flags & 0x20) continue;
        const subrecords = new Map(fields(record));
        const matches = [];
        for (const [alternateField, modelField] of modelFields) {
            const modelData = subrecords.get(modelField);
            if (!modelData || !/\.nif$/i.test(name(modelData))) continue;
            const model = assetPath(name(modelData), 'meshes');
            const data = subrecords.get(alternateField);
            if (!data || !selectedModels.has(model.toLowerCase())) continue;
            for (const entry of alternateTextures(data)) {
                matches.push({ file, form: key, type: record.type, modelField, model,
                    ...entry, textureSet: formKey(entry.textureSet) });
            }
        }
        if (matches.length) matched.set(key, matches);
    }
}

function scanArchive(file, wanted) {
    const handle = fs.openSync(file, 'r');
    try {
        const size = fs.fstatSync(handle).size;
        function read(offset, length) {
            requireFormat(offset >= 0 && length >= 0 && offset + length <= size &&
                length <= 128 * 1024 * 1024, 'Invalid BSA index range');
            const buffer = Buffer.alloc(length);
            requireFormat(fs.readSync(handle, buffer, 0, length, offset) === length, 'Truncated BSA index');
            return buffer;
        }
        const header = read(0, 36);
        const version = header.readUInt32LE(4);
        requireFormat(tag(header, 0) === 'BSA\0' && [104, 105].includes(version), 'Expected BSA version 104 or 105');
        requireFormat((header.readUInt32LE(12) & 3) === 3, 'BSA lacks a folder or file name table');
        const folderCount = header.readUInt32LE(16);
        const fileCount = header.readUInt32LE(20);
        const fileNameBytes = header.readUInt32LE(28);
        const stride = version === 105 ? 24 : 16;
        const folderOffset = header.readUInt32LE(8);
        const folders = read(folderOffset, folderCount * stride);
        const blocksOffset = folderOffset + folders.length;
        const blocks = read(blocksOffset, folderCount + header.readUInt32LE(24) + fileCount * 16);
        const names = read(blocksOffset + blocks.length, fileNameBytes);
        const found = new Set();
        let block = 0, nameOffset = 0, filesRead = 0;
        for (let index = 0; index < folderCount; ++index) {
            const count = folders.readUInt32LE(index * stride + 8);
            const length = blocks.readUInt8(block++);
            requireFormat(length > 0 && blocks[block + length - 1] === 0 &&
                block + length + count * 16 <= blocks.length, 'Invalid BSA folder block');
            const folder = name(blocks.subarray(block, block + length)).replaceAll('\\', '/').toLowerCase();
            block += length + count * 16;
            for (let entry = 0; entry < count; ++entry) {
                const end = names.indexOf(0, nameOffset);
                requireFormat(end > nameOffset, 'Invalid BSA file name table');
                const base = names.toString('utf8', nameOffset, end).toLowerCase();
                const asset = folder ? folder + '/' + base : base;
                if (wanted.has(asset)) found.add(asset);
                nameOffset = end + 1;
            }
            filesRead += count;
        }
        requireFormat(filesRead === fileCount && nameOffset === names.length && block === blocks.length,
            'BSA index counts do not match its header');
        return found;
    } finally {
        fs.closeSync(handle);
    }
}

function inspect(options) {
    const assets = new Map();
    function add(value, directory) {
        const relative = assetPath(value, directory);
        const key = relative.toLowerCase();
        if (!assets.has(key)) assets.set(key, { path: relative, loose: [], archives: [] });
        return key;
    }
    const modelKeys = new Set(options.models.map(value => add(value, 'meshes')));
    options.assets.forEach(value => add(value));
    const matched = new Map(), textureSets = new Map();
    for (const file of options.plugins) {
        try {
            collectPlugin(file, modelKeys, matched, textureSets);
        } catch (error) {
            throw new Error(file + ': ' + error.message);
        }
    }
    const alternates = [...matched.values()].flat();
    for (const alternate of alternates) {
        const set = textureSets.get(alternate.textureSet);
        alternate.resolvedTextureSet = set ?? null;
        if (set) Object.values(set.textures).forEach(value => add(value, 'textures'));
    }
    for (const asset of assets.values()) {
        asset.loose = options.roots.map(root => path.resolve(root, asset.path))
            .filter(file => fs.statSync(file, { throwIfNoEntry: false })?.isFile());
    }
    for (const file of options.archives) {
        try {
            for (const key of scanArchive(file, assets)) assets.get(key).archives.push(path.resolve(file));
        } catch (error) {
            throw new Error(file + ': ' + error.message);
        }
    }
    return { alternates, assets: [...assets.values()].map(asset => ({
        ...asset, source: asset.loose[0] ?? asset.archives[0] ?? null,
    })) };
}

try {
    const options = { models: [], assets: [], plugins: [], roots: [], archives: [] };
    const switches = { '--model': 'models', '--asset': 'assets', '--plugin': 'plugins',
        '--root': 'roots', '--archive': 'archives', '--roots-file': 'roots' };
    const args = process.argv.slice(2);
    for (let index = 0; index < args.length; index += 2) {
        const key = switches[args[index]];
        requireFormat(key && args[index + 1] && !args[index + 1].startsWith('--'), 'Invalid argument: ' + args[index]);
        const value = args[index + 1];
        if (args[index] === '--roots-file') {
            options.roots.push(...fs.readFileSync(value, 'utf8').replace(/^\uFEFF/, '').split(/\r?\n/).filter(Boolean));
        } else {
            options[key].push(value);
        }
    }
    requireFormat(options.models.length || options.assets.length,
        'Usage: node Inspect-AssetSources.mjs --model <NIF> [--plugin <ESP/ESM/ESL>] [--asset <Data path>] [--root <directory>] [--archive <BSA>]');
    console.log(JSON.stringify(inspect(options), null, 2));
} catch (error) {
    console.error(error.message);
    process.exitCode = 1;
}

