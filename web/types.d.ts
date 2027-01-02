declare module '*?raw' {
  const text: string
  export default text
}
declare module '*.cpp?wasm' {
  const program: Uint8Array // GoCoder compiles the C++ file for the page
  export default program
}
declare module '*.css'
// what functions/ uses of Node
declare module 'node:fs/promises' {
  export function appendFile(file: string, text: string): Promise<void>
}
