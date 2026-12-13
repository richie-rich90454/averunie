// Copies the Markdown in ../docs into ./content for VitePress, which keeps
// docs/ as the single source of truth and lets the site add its own landing
// page without touching the documentation tree.
import { cp, mkdir, readdir, readFile, rm, writeFile } from 'node:fs/promises'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const siteDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const docsDir = path.resolve(siteDir, '..', 'docs')
const contentDir = path.join(siteDir, 'content')
const sections = ['user-guide', 'formats', 'accessibility', 'architecture', 'development']

async function copyMarkdown(source, destination) {
  const isReadme = path.basename(source) === 'README.md'
  const target = isReadme
    ? path.join(path.dirname(destination), 'index.md')
    : destination
  const body = isReadme
    ? `---\neditLink: false\n---\n\n${await readFile(source, 'utf8')}`
    : await readFile(source, 'utf8')
  await mkdir(path.dirname(target), { recursive: true })
  await writeFile(target, body)
}

async function copyTree(source, destination) {
  for (const entry of await readdir(source, { withFileTypes: true })) {
    const from = path.join(source, entry.name)
    const to = path.join(destination, entry.name)
    if (entry.isDirectory()) {
      await copyTree(from, to)
    } else if (entry.name.endsWith('.md')) {
      await copyMarkdown(from, to)
    }
  }
}

await rm(contentDir, { recursive: true, force: true })
await mkdir(contentDir, { recursive: true })

for (const section of sections) {
  await copyTree(path.join(docsDir, section), path.join(contentDir, section))
}

await cp(path.join(siteDir, 'landing.md'), path.join(contentDir, 'index.md'))
await mkdir(path.join(contentDir, 'images'), { recursive: true })
await cp(
  path.join(docsDir, 'images', 'averunie-workspace.png'),
  path.join(contentDir, 'images', 'averunie-workspace.png'),
)
await cp(path.join(siteDir, 'public'), path.join(contentDir, 'public'), { recursive: true })

console.log(`Synced documentation into ${path.relative(process.cwd(), contentDir)}`)
