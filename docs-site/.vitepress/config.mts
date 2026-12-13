import { defineConfig } from 'vitepress'

export default defineConfig({
  title: 'Averunie',
  titleTemplate: ':title - Averunie documentation',
  description:
    'Documentation for Averunie, a local-first document accessibility and transformation environment.',
  lang: 'en-US',
  srcDir: 'content',
  appearance: true,
  ignoreDeadLinks: true,
  head: [
    ['meta', { name: 'theme-color', content: '#1F4FD8' }],
  ],
  themeConfig: {
    logo: undefined,
    nav: [
      { text: 'Home', link: '/' },
      { text: 'User guide', link: '/user-guide/' },
      { text: 'Formats', link: '/formats/support-matrix' },
      { text: 'Accessibility', link: '/accessibility/rules' },
      { text: 'Architecture', link: '/architecture/overview' },
      { text: 'Development', link: '/development/building' },
      { text: 'GitHub', link: 'https://github.com/richie-rich90454/averunie' },
    ],
    sidebar: [
      {
        text: 'User guide',
        items: [
          { text: 'Overview', link: '/user-guide/' },
          { text: 'Installation', link: '/user-guide/installation' },
          { text: 'Workspaces', link: '/user-guide/workspaces' },
          { text: 'FAQ', link: '/user-guide/faq' },
        ],
      },
      {
        text: 'Formats',
        items: [{ text: 'Support matrix', link: '/formats/support-matrix' }],
      },
      {
        text: 'Accessibility',
        items: [{ text: 'Rules', link: '/accessibility/rules' }],
      },
      {
        text: 'Architecture',
        items: [
          { text: 'Overview', link: '/architecture/overview' },
          { text: 'Decisions', link: '/architecture/decisions' },
        ],
      },
      {
        text: 'Development',
        items: [
          { text: 'Building', link: '/development/building' },
          { text: 'Coding standards', link: '/development/coding-standards' },
          { text: 'Contributing in depth', link: '/development/contributing-deep' },
          { text: 'Releasing', link: '/development/releasing' },
          { text: 'Release checklist', link: '/development/release-checklist' },
        ],
      },
      {
        text: 'Development records',
        items: [
          { text: 'Performance benchmarks', link: '/development/performance' },
          { text: 'Static analysis', link: '/development/static-analysis' },
          { text: 'Plan compliance audit', link: '/development/plan-compliance' },
        ],
      },
    ],
    search: {
      provider: 'local',
    },
    editLink: {
      pattern: 'https://github.com/richie-rich90454/averunie/edit/main/docs/:path',
      text: 'Edit this page on GitHub',
    },
    socialLinks: [
      { icon: 'github', link: 'https://github.com/richie-rich90454/averunie' },
    ],
    footer: {
      message: 'Averunie is free software under GPL-3.0-or-later.',
      copyright: '',
    },
  },
})
