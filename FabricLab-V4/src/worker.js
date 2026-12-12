onmessage=async ({data})=>{
  try{
    const result=await FabricSolver.solve(data.input,data.seconds,p=>postMessage(p),data.mode)
    postMessage(result)
  }catch(error){postMessage({error:error.message})}
}
