declare module '*?raw' {
  const text: string
  export default text
}
declare module '*.cpp?wasm' {
  const program: Uint8Array // GoCoder compiles the C++ file for the page
  export default program
}
declare module '*.css'
