(() => {
    'use strict';

    // Check raster headers before handing any bytes to the decoder. File extensions and MIME types are hints.
    function dimensions(bytes) {
        const text = (start, length) => String.fromCharCode(...new Uint8Array(bytes.buffer, start, length));
        if (bytes.byteLength >= 24 && text(0, 8) === '\x89PNG\r\n\x1a\n' &&
            bytes.getUint32(8) === 13 && text(12, 4) === 'IHDR') {
            return [bytes.getUint32(16), bytes.getUint32(20)];
        }
        if (bytes.byteLength >= 30 && text(0, 4) === 'RIFF' && text(8, 4) === 'WEBP') {
            const chunk = text(12, 4);
            const length = bytes.getUint32(16, true);
            if (length > bytes.byteLength - 20) return;
            if (chunk === 'VP8X' && length === 10) {
                return [(bytes.getUint32(24, true) & 0xffffff) + 1, (bytes.getUint32(26, true) >>> 8) + 1];
            }
            if (chunk === 'VP8L' && length >= 5 && bytes.getUint8(20) === 0x2f) {
                const size = bytes.getUint32(21, true);
                return [(size & 0x3fff) + 1, ((size >>> 14) & 0x3fff) + 1];
            }
            if (chunk === 'VP8 ' && length >= 10 && text(23, 3) === '\x9d\x01\x2a') {
                return [bytes.getUint16(26, true) & 0x3fff, bytes.getUint16(28, true) & 0x3fff];
            }
        }
        if (bytes.byteLength < 4 || bytes.getUint16(0) !== 0xffd8) return;
        for (let pos = 2; pos + 4 <= bytes.byteLength;) {
            if (bytes.getUint8(pos++) !== 0xff) return;
            while (pos < bytes.byteLength && bytes.getUint8(pos) === 0xff) pos++;
            if (pos + 3 > bytes.byteLength) return;
            const marker = bytes.getUint8(pos++);
            const length = bytes.getUint16(pos);
            if (length < 2 || pos + length > bytes.byteLength || marker === 0xda || marker === 0xd9) return;
            if (marker === 0xc0 || marker === 0xc1 || marker === 0xc2) {
                if (length < 8) return;
                return [bytes.getUint16(pos + 5), bytes.getUint16(pos + 3)];
            }
            pos += length;
        }
    }

    async function encode(file) {
        const bytes = await file.arrayBuffer();
        const size = dimensions(new DataView(bytes));
        if (!size || size.some(value => !value || value > 8192)) return;
        const image = await createImageBitmap(new Blob([bytes]));
        try {
            const { width, height } = image;
            if (width > 8192 || height > 8192) return;
            const units = Math.min(512, Math.floor(width / 2), Math.floor(height / 3));
            if (!units) return;
            const canvas = document.createElement('canvas');
            canvas.width = units * 2;
            canvas.height = units * 3;
            const ctx = canvas.getContext('2d');
            ctx.fillStyle = '#0b111b';
            ctx.fillRect(0, 0, canvas.width, canvas.height);
            const scale = Math.min(width / 2, height / 3);
            const w = scale * 2, h = scale * 3;
            ctx.drawImage(image, (width - w) / 2, (height - h) / 2, w, h, 0, 0, canvas.width, canvas.height);
            const prefix = 'data:image/jpeg;base64,';
            const result = canvas.toDataURL('image/jpeg', 0.9);
            if (result.startsWith(prefix)) return result.slice(prefix.length);
        } finally {
            image.close();
        }
    }

    window.OwnCover = { encode };
})();
