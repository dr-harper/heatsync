// Per-page OG share card generator.
//
// Build-time endpoint: for every doc in the `docs` content collection,
// emit a 1200×630 PNG that Slack / Twitter / Discord / iMessage / etc.
// render in link previews. Replaces the generic site favicon with a
// branded card carrying the page title + a short tag, so a shared
// /heatsync/dhw-schedule/ link no longer looks like spam.
//
// Pipeline: satori (React-like JSX → SVG) → resvg-js (SVG → PNG bytes).
// Both run in Node at build time, so the GitHub Pages static deploy
// ships a real .png per page. Cards are ~30-60 KB each.
//
// Wiring: <meta property="og:image"> in src/components/Head.astro
// references /heatsync/og/<page-slug>.png. Astro's `getStaticPaths`
// here decides which slugs to pre-render — we pull from the content
// collection so any new doc gets a card for free on next build.
import type { APIRoute, GetStaticPaths } from 'astro';
import { getCollection } from 'astro:content';
import satori from 'satori';
import { Resvg } from '@resvg/resvg-js';
import fs from 'node:fs';
import path from 'node:path';

// Load a system-friendly sans for satori. Satori needs real font bytes
// (it doesn't have a default), so we ship Inter as a build-time
// dependency. Atkinson Hyperlegible or any other open font would
// work too; Inter is widely cached and small.
//
// Sourced from Google Fonts. ~50 KB after subsetting.
const FONT_REGULAR = fs.readFileSync(
  path.resolve('./public/og-fonts/Inter-Regular.ttf')
);
const FONT_BOLD = fs.readFileSync(
  path.resolve('./public/og-fonts/Inter-Bold.ttf')
);

export const getStaticPaths: GetStaticPaths = async () => {
  const docs = await getCollection('docs');
  const paths = docs.map((doc) => ({
    params: { slug: doc.id.replace(/\.(md|mdx)$/, '') },
    props: {
      title: doc.data.title || 'HeatSync',
      description: doc.data.description || '',
    },
  }));
  // Also generate an /og/index.png for the landing page (slug = '').
  paths.push({
    params: { slug: 'index' },
    props: {
      title: 'HeatSync',
      description: 'ESP32 Smart Controller for Samsung Heat Pumps',
    },
  });
  return paths;
};

interface Props { title: string; description: string }

export const GET: APIRoute<Props> = async ({ props }) => {
  const { title, description } = props;

  // Layout — JSX understood by satori. Keep it minimal:
  //   - HeatSync brand + wave mark at top
  //   - Big title (auto-shrinks via fontSize tier)
  //   - Description body (capped)
  //   - "heatsync.dev" footer
  // 1200×630 is the OpenGraph standard. Card is 60 px padded.
  const titleSize = title.length > 40 ? 56 : title.length > 28 ? 68 : 84;

  const svg = await satori(
    {
      type: 'div',
      props: {
        style: {
          width: '1200px',
          height: '630px',
          display: 'flex',
          flexDirection: 'column',
          justifyContent: 'space-between',
          padding: '72px 80px',
          background: 'linear-gradient(135deg, #020617 0%, #0f172a 60%, #082f39 100%)',
          color: '#f8fafc',
          fontFamily: 'Inter',
        },
        children: [
          // Top row: brand mark + name
          {
            type: 'div',
            props: {
              style: { display: 'flex', alignItems: 'center', gap: '20px' },
              children: [
                // Inline cyan wave SVG matching the HeatSync mark
                {
                  type: 'svg',
                  props: {
                    width: 56, height: 56, viewBox: '0 0 48 48', fill: 'none',
                    children: [
                      { type: 'path', props: {
                        d: 'M4 28 Q12 16, 20 24 T36 24 T44 28',
                        stroke: '#22d3ee', strokeWidth: 3, strokeLinecap: 'round',
                      }},
                      { type: 'path', props: {
                        d: 'M4 36 Q12 24, 20 32 T36 32 T44 36',
                        stroke: '#22d3ee', strokeWidth: 3, strokeLinecap: 'round',
                        opacity: 0.55,
                      }},
                    ],
                  },
                },
                {
                  type: 'span',
                  props: {
                    style: { fontSize: 36, fontWeight: 700, letterSpacing: '-0.02em' },
                    children: 'HeatSync',
                  },
                },
              ],
            },
          },
          // Middle: big title + description
          {
            type: 'div',
            props: {
              style: { display: 'flex', flexDirection: 'column', gap: '24px' },
              children: [
                {
                  type: 'div',
                  props: {
                    style: {
                      fontSize: titleSize, fontWeight: 700,
                      letterSpacing: '-0.02em', lineHeight: 1.1, maxWidth: '1040px',
                    },
                    children: title,
                  },
                },
                description ? {
                  type: 'div',
                  props: {
                    style: {
                      fontSize: 28, lineHeight: 1.4, color: '#94a3b8',
                      maxWidth: '1040px', display: 'flex',
                    },
                    children: description.length > 180
                      ? description.slice(0, 177) + '…'
                      : description,
                  },
                } : { type: 'div', props: {} },
              ],
            },
          },
          // Bottom row: URL + accent rule
          {
            type: 'div',
            props: {
              style: {
                display: 'flex', alignItems: 'center', gap: '20px',
                fontSize: 22, color: '#475569', fontFamily: 'Inter',
              },
              children: [
                {
                  type: 'div',
                  props: {
                    style: { width: 60, height: 3, background: '#22d3ee' },
                  },
                },
                {
                  type: 'span',
                  props: { children: 'heatsync.dev' },
                },
              ],
            },
          },
        ],
      },
    },
    {
      width: 1200, height: 630,
      fonts: [
        { name: 'Inter', data: FONT_REGULAR, weight: 400, style: 'normal' },
        { name: 'Inter', data: FONT_BOLD,    weight: 700, style: 'normal' },
      ],
    }
  );

  const png = new Resvg(svg, { background: '#020617' }).render().asPng();
  return new Response(png, {
    headers: { 'Content-Type': 'image/png' },
  });
};
