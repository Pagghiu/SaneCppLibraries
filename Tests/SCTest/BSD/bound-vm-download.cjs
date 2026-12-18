// The pinned vmactions actions retry downloading AnyVM, but their HTTPS
// requests have no deadline. Bound just that small bootstrap download so
// the existing retry logic can recover from a stalled GitHub connection.
const https = require('node:https');

const originalGet = https.get;
https.get = function (url, ...args) {
    const request = originalGet.call(this, url, ...args);
    if (typeof url !== 'string') {
        return request;
    }

    const parsed = new URL(url);
    const isAnyVM = parsed.hostname === 'github.com' &&
        /^\/anyvm-org\/anyvm\/releases\/download\/v[^/]+\/anyvm\.py$/.test(parsed.pathname);
    const isAnyVMAsset = parsed.hostname === 'release-assets.githubusercontent.com' &&
        (parsed.searchParams.get('rscd') || '').includes('filename=anyvm.py');
    if (!isAnyVM && !isAnyVMAsset) {
        return request;
    }

    const deadline = setTimeout(() => {
        request.destroy(new Error('AnyVM bootstrap download exceeded 20 seconds'));
    }, 20_000);
    request.once('close', () => clearTimeout(deadline));
    request.once('response', response => {
        // Redirects create a separate request with its own deadline.
        if (response.statusCode >= 300 && response.statusCode < 400) {
            clearTimeout(deadline);
        }
    });
    return request;
};
