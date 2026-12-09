// Cloudflare Pages advanced mode: force all pages.dev hosts to the Access-protected custom domain.
// A request to the custom domain is served normally through the Pages static asset binding.
const CANONICAL_ORIGIN = 'https://voracle.fox3000foxy.com';
export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.hostname === 'voracle-wasm.pages.dev' || url.hostname.endsWith('.voracle-wasm.pages.dev')) {
      const target = new URL(url.pathname + url.search, CANONICAL_ORIGIN);
      return Response.redirect(target.toString(), 308);
    }
    return env.ASSETS.fetch(request);
  },
};
