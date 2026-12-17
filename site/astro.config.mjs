// @ts-check
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

// HeatSync docs site — deployed to GitHub Pages at
// https://heatsync.dev/ (custom domain, apex). Locally `npm run dev`
// serves at http://localhost:4321/. GitHub Pages redirects the old
// dr-harper.github.io/heatsync/* URLs to the new apex for a period
// after custom-domain activation.
export default defineConfig({
  site: 'https://heatsync.dev',
  integrations: [
    starlight({
      title: 'HeatSync',
      description:
        'Open-source ESP32 controller and gateway for Samsung NASA-protocol heat pumps.',
      logo: {
        src: './src/assets/heatsync-mark.svg',
        replacesTitle: false,
      },
      favicon: '/favicon.svg',
      customCss: ['./src/styles/heatsync.css'],
      // Force dark theme — see heatsync.css comment for context. The
      // inline script runs before Starlight's own theme-init reads
      // localStorage, so the OS preference / saved selection can't win.
      head: [
        {
          tag: 'script',
          content:
            "document.documentElement.dataset.theme='dark';" +
            "try{localStorage.setItem('starlight-theme','dark')}catch(e){}",
        },
      ],
      // Replace Starlight's default header with our own — adds inline
      // primary nav between the brand and the search box on ≥ 50em.
      // Below that breakpoint the inline links hide; Starlight's
      // existing mobile sidebar burger already covers small viewports.
      components: {
        Header: './src/components/Header.astro',
        Head:   './src/components/Head.astro',
      },
      social: [
        {
          icon: 'github',
          label: 'GitHub',
          href: 'https://github.com/dr-harper/heatsync',
        },
      ],
      editLink: {
        baseUrl: 'https://github.com/dr-harper/heatsync/edit/main/site/',
      },
      lastUpdated: true,
      sidebar: [
        {
          label: 'Start here',
          items: [
            { label: 'What is HeatSync?', slug: 'index' },
            { label: 'Try the live demo', link: '/demo/', attrs: { target: '_blank' } },
            { label: 'Hardware', slug: 'hardware' },
            { label: 'First boot', slug: 'install' },
          ],
        },
        {
          label: 'Using HeatSync',
          items: [
            { label: 'Dashboard tour', slug: 'dashboard' },
            { label: 'Smart hot water', slug: 'dhw-schedule' },
            { label: 'Room reference', slug: 'room-reference' },
            { label: 'Home Assistant', slug: 'home-assistant' },
            { label: 'HA template cookbook', slug: 'ha-cookbook' },
            { label: 'Bus writes & safety', slug: 'bus-writes' },
            { label: 'Privacy & data', slug: 'privacy' },
            { label: 'About', slug: 'about' },
          ],
        },
        {
          label: 'Reference',
          items: [
            { label: 'Architecture', slug: 'reference/architecture' },
            { label: 'HTTP API', slug: 'reference/http-api' },
            { label: 'NASA register codes', slug: 'reference/nasa-codes' },
            { label: 'FSV explainer', slug: 'reference/fsv' },
            { label: 'Heat-loss analyser', slug: 'reference/heat-loss' },
            { label: 'How HeatSync compares', slug: 'reference/comparison' },
            { label: 'Roadmap', slug: 'reference/roadmap' },
            { label: 'Changelog', slug: 'reference/changelog' },
          ],
        },
      ],
    }),
  ],
});
